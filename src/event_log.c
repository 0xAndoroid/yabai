#include <stdatomic.h>
#include <dispatch/dispatch.h>
#include <errno.h>

#define EVENT_LOG_CAPACITY 4096
#define EVENT_LOG_LIMIT (8 * 1024 * 1024)
#define EVENT_LOG_INTERVAL (100 * NSEC_PER_MSEC)

struct log_record
{
    struct event_log_fields fields;
    uint64_t time_ns, wall_ms;
    unsigned repeats, order_count;
    size_t command_size;
    bool verbose;
    union {
        struct {
            char app[64];
            UniChar title[128];
            int title_length;
        };
        uint32_t order[16];
        char command[320];
    };
};

static struct {
    atomic_int level, error;
    atomic_bool notified;
    atomic_uint_fast64_t head, tail, dropped;
    struct {
        atomic_bool ready;
        struct log_record record;
    } slots[EVENT_LOG_CAPACITY];
    dispatch_semaphore_t wake;
    int major, minor, patch;
} g_log;

static enum event_log_level event_log_level(void)
{
    return atomic_load_explicit(&g_log.level, memory_order_relaxed);
}

static int event_log_set_level(enum event_log_level level)
{
    atomic_store(&g_log.level, level);
    int error = atomic_load(&g_log.error);
    if (error) atomic_store(&g_log.level, EVENT_LOG_OFF);
    return level == EVENT_LOG_OFF ? 0 : error;
}

static void event_log_notify(void)
{
    if (!atomic_exchange(&g_log.notified, true)) dispatch_semaphore_signal(g_log.wake);
}

static struct log_record *event_log_slot(uint64_t index)
{
    return &g_log.slots[index % EVENT_LOG_CAPACITY].record;
}

// Reserve once, even for a multi-slot command. A stalled producer can delay
// the reader, but never another producer. Only the first slot is published.
static struct log_record *event_log_reserve(size_t count, uint64_t *index)
{
    uint64_t head = atomic_load(&g_log.head);
    if (head - atomic_load(&g_log.tail) + count > EVENT_LOG_CAPACITY ||
        !atomic_compare_exchange_strong(&g_log.head, &head, head + count)) {
        atomic_fetch_add(&g_log.dropped, 1);
        event_log_notify();
        return NULL;
    }
    *index = head;
    struct log_record *r = event_log_slot(head);
    r->time_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    r->wall_ms = clock_gettime_nsec_np(CLOCK_REALTIME) / NSEC_PER_MSEC;
    r->command_size = r->order_count = r->repeats = 0;
    r->verbose = event_log_level() == EVENT_LOG_VERBOSE;
    r->title_length = -1;
    r->app[0] = 0;
    return r;
}

static void event_log_publish(uint64_t index)
{
    atomic_store_explicit(&g_log.slots[index % EVENT_LOG_CAPACITY].ready, true, memory_order_release);
    event_log_notify();
}

static void event_log_push(struct event_log_fields fields, struct window *window, struct application *application)
{
    uint64_t index;
    struct log_record *r = event_log_reserve(1, &index);
    if (!r) return;
    if (window) {
        fields.wid = window->id;
        application = window->application;
        if (r->verbose) {
            CFIndex length = window->title ? CFStringGetLength(window->title) : 0;
            r->title_length = min(length, array_count(r->title));
            if (length) CFStringGetCharacters(window->title, CFRangeMake(0, r->title_length), r->title);
        }
    }
    if (application) {
        fields.pid = application->pid;
        if (application->name) {
            size_t len = strnlen(application->name, sizeof(r->app)-1);
            memcpy(r->app, application->name, len);
            r->app[len] = 0;
        }
    }
    r->fields = fields;
    event_log_publish(index);
}

static void event_log_order(uint64_t sid, const uint32_t *list, int count)
{
    if (!event_log_level() || count <= 0) return;
    uint64_t index;
    struct log_record *r = event_log_reserve(1, &index);
    if (!r) return;
    r->fields = (struct event_log_fields){ .kind = "z_order", .sid = sid, LOG_VALUE("count", count) };
    r->order_count = min(count, array_count(r->order));
    memcpy(r->order, list, r->order_count * sizeof(*list));
    event_log_publish(index);
}

// DAEMON_MESSAGE runs serially on the event thread. daemon_fail's format
// strings are static; its substitutions can contain arbitrary private text.
static uint64_t log_command_id;
static const char *log_command_error;
static bool log_command_started;
static struct log_record *log_parsing;
static uint64_t log_parsing_index;
static const char *log_next_token, *log_current_token, *log_end;

static size_t event_log_blocks(size_t bytes)
{
    size_t block = sizeof(event_log_slot(0)->command);
    return bytes ? (bytes + block - 1) / block : 1;
}

static void event_log_command(const char *message, size_t size)
{
    ++log_command_id;
    log_command_error = NULL;
    log_command_started = event_log_level() && size;
    if (!log_command_started) return;
    bool verbose = event_log_level() == EVENT_LOG_VERBOSE;
    struct log_record *r = event_log_reserve(verbose ? event_log_blocks(size) : 1, &log_parsing_index);
    if (!r) return;
    r->fields = (struct event_log_fields){ .kind = "command", LOG_VALUE("command_id", log_command_id) };
    if (!verbose) {
        // Reserve the command's position before its effects. Publish only after
        // the parser has filled in the accepted arguments, never the raw wire.
        log_parsing = r;
        log_next_token = message;
        log_end = message + size;
        log_current_token = NULL;
        r->command_size = 1;
        r->command[0] = 0;
        return;
    }
    r->command_size = size;
    for (size_t offset = 0, i = log_parsing_index; offset < size; offset += sizeof(r->command), ++i) {
        memcpy(event_log_slot(i)->command, message + offset, min(size - offset, sizeof(r->command)));
    }
    event_log_publish(log_parsing_index);
}

// One empty field per top-level token until the parser recognizes it. Ignore
// lookahead repeats and nested selectors inside rule key/value strings.
static void event_log_token(const char *text, size_t length)
{
    struct log_record *r = log_parsing;
    if (!r || text != log_next_token || !length) return;
    log_next_token = text + length + 1;
    if (r->command_size == sizeof(r->command)) return;
    log_current_token = text;
    r->command[r->command_size++] = 0;
}

static void event_log_accept(const char *text, size_t length)
{
    struct log_record *r = log_parsing;
    if (!r || text != log_current_token || text + length + 1 != log_next_token) return;
    if (length > sizeof(r->command) - r->command_size) return;
    // parse_properties splits a validated property list in place.
    char *dst = r->command + r->command_size - 2;
    for (size_t i = 0; i < length; ++i) dst[i] = text[i] ? text[i] : ',';
    r->command_size += length;
    r->command[r->command_size-2] = r->command[r->command_size-1] = 0;
    log_current_token = NULL;
}

static void event_log_failure(const char *format)
{
    log_command_error = format;
}

static void event_log_result(void)
{
    if (!log_command_started) return;
    if (log_parsing) {
        if (log_next_token < log_end && *log_next_token) event_log_token(log_next_token, log_end - log_next_token - 1);
        event_log_publish(log_parsing_index);
        log_parsing = NULL;
    }
    event_log_push((struct event_log_fields){
        .kind = "command_result", LOG_VALUE("command_id", log_command_id),
        .result = log_command_error ? "error" : "ok", .reason = log_command_error
    }, NULL, NULL);
}

static NSArray *event_log_args(uint64_t index, struct log_record *r)
{
    NSMutableData *data = [NSMutableData dataWithLength:r->command_size + 1];
    char *bytes = data.mutableBytes;
    for (size_t offset = 0; offset < r->command_size; offset += sizeof(r->command)) {
        memcpy(bytes + offset, event_log_slot(index++)->command, min(r->command_size - offset, sizeof(r->command)));
    }
    NSMutableArray *args = [NSMutableArray array];
    for (const char *arg = bytes; arg < bytes + r->command_size - 1; arg += strlen(arg) + 1) {
        bool show = r->verbose || *arg;
        [args addObject:show ? ([NSString stringWithUTF8String:arg] ?: @"<invalid UTF-8>") : @"<redacted>"];
    }
    return args;
}

struct log_file
{
    int directory, fd;
    off_t size;
    dev_t device;
    ino_t inode;
    NSMutableData *buffer;
};

static bool event_log_open(struct log_file *file)
{
    int flags = O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    file->fd = openat(file->directory, "events.log", flags, 0600);
    struct stat st;
    if (file->fd < 0 || fstat(file->fd, &st)) return false;
    if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid()) { errno = EPERM; return false; }
    if (fchmod(file->fd, 0600)) return false;
    file->device = st.st_dev;
    file->inode = st.st_ino;
    file->size = st.st_size;
    return true;
}

static bool event_log_directory(struct log_file *file)
{
    const char *home = getenv("HOME");
    if (!home || !*home) home = NSHomeDirectory().fileSystemRepresentation;
    if (!home || !*home) { errno = ENOENT; return false; }
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/Library/Logs/yabai", home) >= (int)sizeof(path)) { errno = ENAMETOOLONG; return false; }
    for (char *p = path + strlen(home) + 1;; ++p) {
        if (*p && *p != '/') continue;
        char c = *p;
        *p = 0;
        if (mkdir(path, 0700) && errno != EEXIST) return false;
        if (!c) break;
        *p = c;
    }
    file->directory = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    return file->directory >= 0 && event_log_open(file);
}

static bool event_log_flush(struct log_file *file)
{
    size_t length = file->buffer.length;
    if (!length) return true;
    struct stat named;
    if (fstatat(file->directory, "events.log", &named, AT_SYMLINK_NOFOLLOW) ||
        named.st_dev != file->device || named.st_ino != file->inode ||
        named.st_nlink != 1 || (named.st_mode & 0777) != 0600 || named.st_uid != geteuid()) {
        close(file->fd);
        if (!event_log_open(file)) return false;
    } else {
        file->size = named.st_size;
    }
    if (file->size > EVENT_LOG_LIMIT - (off_t)length) {
        close(file->fd);
        file->fd = -1;
        if (renameat(file->directory, "events.log", file->directory, "events.log.1") || !event_log_open(file)) return false;
    }
    ssize_t written;
    do {
        written = write(file->fd, file->buffer.bytes, length);
    } while (written < 0 && errno == EINTR);
    if (written != (ssize_t)length) {
        if (written >= 0) {
            if (written > 0) ftruncate(file->fd, file->size);
            errno = ENOSPC;
        }
        return false;
    }
    file->size += written;
    file->buffer.length = 0;
    return true;
}

static bool event_log_write(struct log_file *file, NSDictionary *object)
{
    NSData *line = [NSJSONSerialization dataWithJSONObject:object options:0 error:NULL];
    if (!line) { errno = EINVAL; return false; }
    if (line.length >= EVENT_LOG_LIMIT) { errno = EFBIG; return false; }
    if (file->buffer.length + line.length + 1 > EVENT_LOG_LIMIT && !event_log_flush(file)) return false;
    [file->buffer appendData:line];
    [file->buffer appendBytes:"\n" length:1];
    return file->buffer.length < 65536 || event_log_flush(file);
}

static void event_log_startup(NSMutableDictionary *json)
{
    uint32_t config;
    struct stat st;
    json[@"version"] = [NSString stringWithFormat:@"%d.%d.%d", g_log.major, g_log.minor, g_log.patch];
    json[@"macos"] = [NSProcessInfo processInfo].operatingSystemVersionString;
    if (!csr_get_active_config(&config)) {
        json[@"sip"] = config ? @"custom" : @"enabled";
        json[@"csr_config"] = @(config);
    } else {
        json[@"sip"] = @"unknown";
    }
    json[@"sa_socket"] = @(!lstat(g_sa_socket_file, &st) && S_ISSOCK(st.st_mode));
}

// The event thread queues this after applying the frame and attempting any
// raise. Use WindowServer's snapshot, not the daemon's mutable window table.
struct order_sample { NSArray *windows; uint64_t time_ns; };

static void event_log_zoom_order(NSMutableDictionary *json, uint32_t wid, struct order_sample *sample)
{
    NSArray *list = sample->windows;
    json[@"sampled_after_ns"] = @(sample->time_ns);
    NSUInteger limit = MIN(list.count, 128), target = 0;
    while (target < limit && [list[target][(id)kCGWindowNumber] unsignedIntValue] != wid) ++target;
    if (target == limit) {
        json[@"rank"] = [NSNull null];
        json[@"order_unknown"] = !list ? @"query failed" : list.count > limit ? @"sample limit" : @"not on screen";
        return;
    }
    json[@"rank"] = @(target + 1);
    CGRect bounds;
    bool known = CGRectMakeWithDictionaryRepresentation((CFDictionaryRef)list[target][(id)kCGWindowBounds], &bounds);
    NSMutableArray *front = [NSMutableArray array];
    NSUInteger overlaps = 0;
    for (NSUInteger i = 0; i < target; ++i) {
        NSDictionary *window = list[i];
        CGRect rect;
        if (!CGRectMakeWithDictionaryRepresentation((CFDictionaryRef)window[(id)kCGWindowBounds], &rect)) known = false;
        bool intersects = known && CGRectIntersectsRect(bounds, rect) && [window[(id)kCGWindowAlpha] doubleValue] > 0;
        if (intersects) ++overlaps;
        if (front.count < 16) {
            [front addObject:@{ @"window": window[(id)kCGWindowNumber] ?: [NSNull null],
                                @"app": window[(id)kCGWindowOwnerName] ?: @"unknown",
                                @"layer": window[(id)kCGWindowLayer] ?: [NSNull null],
                                @"overlaps": known ? @(intersects) : [NSNull null] }];
        }
    }
    json[@"in_front"] = front;
    json[@"overlapping_in_front"] = known ? @(overlaps) : [NSNull null];
}

static bool event_log_emit(struct log_file *file, struct log_record *r, uint64_t index, struct order_sample *sample)
{
    @autoreleasepool {
        struct event_log_fields f = r->fields;
        NSMutableDictionary *json = [NSMutableDictionary dictionary];
        json[@"wall_ms"] = @(r->wall_ms);
        json[@"mono_ns"] = @(r->time_ns);
        json[@"event"] = @(f.kind);
        if (f.wid) json[@"window"] = @(f.wid);
        if (f.other_wid) json[@"other_window"] = @(f.other_wid);
        if (f.sid) json[@"space"] = @(f.sid);
        if (f.from_sid) json[@"from_space"] = @(f.from_sid);
        if (f.did) json[@"display"] = @(f.did);
        if (f.pid) json[@"pid"] = @(f.pid);
        if (f.reason) json[@"reason"] = [@(f.reason) stringByTrimmingCharactersInSet:[NSCharacterSet newlineCharacterSet]];
        if (f.result) json[@"result"] = @(f.result);
        if (f.key) json[@(f.key)] = @(f.value);
        if (r->repeats) json[@"coalesced"] = @(r->repeats);
        if (f.geometry) {
            CGRect b = f.frame;
            if (isfinite(b.origin.x) && isfinite(b.origin.y) && isfinite(b.size.width) && isfinite(b.size.height))
                json[@"frame"] = @[@(b.origin.x), @(b.origin.y), @(b.size.width), @(b.size.height)];
        }
        if (r->command_size) {
            json[@"args"] = event_log_args(index, r);
        } else if (r->order_count) {
            NSMutableArray *order = [NSMutableArray array];
            for (unsigned i = 0; i < r->order_count; ++i) [order addObject:@(r->order[i])];
            json[@"front_to_back"] = order;
        } else {
            if (*r->app) json[@"app"] = [NSString stringWithUTF8String:r->app] ?: @"<invalid UTF-8>";
            if (r->title_length >= 0) {
                int length = r->title_length;
                if (length && CFStringIsSurrogateHighCharacter(r->title[length-1])) --length;
                NSString *title = [NSString stringWithCharacters:r->title length:length];
                json[@"title"] = [title canBeConvertedToEncoding:NSUTF8StringEncoding] ? title : @"<invalid UTF-16>";
            }
        }
        if (!strcmp(f.kind, "start")) event_log_startup(json);
        if (sample) event_log_zoom_order(json, f.wid, sample);
        return event_log_write(file, json);
    }
}

static void event_log_drain(struct log_file *file)
{
    struct log_record pending[16], zoom[128];
    int count = 0, zoom_count = 0;
    uint64_t deadline = 0;
    for (;;) {
        atomic_exchange(&g_log.notified, false);
        uint64_t dropped = atomic_exchange(&g_log.dropped, 0);
        if (dropped) {
            struct log_record r = { .fields = { .kind = "dropped", LOG_VALUE("count", dropped) }, .title_length = -1,
                                    .time_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW), .wall_ms = clock_gettime_nsec_np(CLOCK_REALTIME) / NSEC_PER_MSEC };
            if (!event_log_emit(file, &r, 0, NULL)) return;
        }
        uint64_t tail = atomic_load(&g_log.tail);
        uint64_t end = atomic_load(&g_log.head);
        while (tail != end && atomic_load_explicit(&g_log.slots[tail % EVENT_LOG_CAPACITY].ready, memory_order_acquire)) {
            struct log_record *r = event_log_slot(tail);
            if (!r->fields.geometry || count == array_count(pending) || r->time_ns >= deadline) {
                for (int i = 0; i < count; ++i) if (!event_log_emit(file, &pending[i], 0, NULL)) return;
                count = 0;
            }
            if (r->fields.geometry) {
                if (!count) deadline = r->time_ns + EVENT_LOG_INTERVAL;
                for (int i = 0; i < count; ++i) {
                    struct event_log_fields *f = &pending[i].fields;
                    if (f->wid == r->fields.wid && !strcmp(f->kind, r->fields.kind) && f->value == r->fields.value &&
                        f->reason == r->fields.reason && f->result == r->fields.result) {
                        r->repeats = pending[i].repeats + 1;
                        memmove(&pending[i], &pending[i+1], (--count - i) * sizeof(*pending));
                        break;
                    }
                }
                pending[count++] = *r;
            } else if (!strcmp(r->fields.kind, "zoom_order")) {
                if (zoom_count < array_count(zoom)) zoom[zoom_count++] = *r;
                else atomic_fetch_add(&g_log.dropped, 1);
            } else if (!event_log_emit(file, r, tail, NULL)) return;
            size_t blocks = event_log_blocks(r->command_size);
            atomic_store(&g_log.slots[tail % EVENT_LOG_CAPACITY].ready, false);
            tail += blocks;
            atomic_store(&g_log.tail, tail);
        }
        uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (count && now >= deadline) {
            for (int i = 0; i < count; ++i) if (!event_log_emit(file, &pending[i], 0, NULL)) return;
            count = 0;
        }
        // AXRaise can succeed a few frames before WindowServer changes order.
        // Keep draining other records; zoom events due together share a snapshot.
        if (zoom_count && now >= zoom[0].time_ns + EVENT_LOG_INTERVAL) {
            @autoreleasepool {
                struct order_sample sample;
                sample.windows = [(NSArray *)CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID) autorelease];
                sample.time_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                int due = 0;
                while (due < zoom_count && now >= zoom[due].time_ns + EVENT_LOG_INTERVAL) {
                    if (!event_log_emit(file, &zoom[due++], 0, &sample)) return;
                }
                zoom_count -= due;
                memmove(zoom, zoom + due, zoom_count * sizeof(*zoom));
            }
        }
        dispatch_time_t timeout = DISPATCH_TIME_FOREVER;
        if (count || zoom_count) {
            uint64_t next = count ? deadline : UINT64_MAX;
            if (zoom_count) next = MIN(next, zoom[0].time_ns + EVENT_LOG_INTERVAL);
            now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            timeout = dispatch_time(DISPATCH_TIME_NOW, next > now ? next - now : 0);
        }
        if (!event_log_flush(file)) return;
        // Batch bursts without a periodic wakeup or a syscall for every command.
        if (!dispatch_semaphore_wait(g_log.wake, timeout)) usleep(4000);
    }
}

static void event_log_disable(int error)
{
    if (!error) error = EIO;
    atomic_store(&g_log.error, error);
    event_log_set_level(EVENT_LOG_OFF);
    warn("yabai: cannot write ~/Library/Logs/yabai/events.log: %s; event logging disabled.\n", strerror(error));
}

static void *event_log_writer(void *context)
{
    (void)context;
    pthread_setname_np("yabai.event-log");
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
    struct log_file file = { .directory = -1, .fd = -1 };
    @autoreleasepool {
        file.buffer = [NSMutableData dataWithCapacity:65536];
        if (event_log_directory(&file)) event_log_drain(&file);
        event_log_disable(errno);
    }
    if (file.fd >= 0) close(file.fd);
    if (file.directory >= 0) close(file.directory);
    return NULL;
}

static void event_log_begin(int major, int minor, int patch)
{
    g_log.major = major;
    g_log.minor = minor;
    g_log.patch = patch;
    g_log.wake = dispatch_semaphore_create(0);
    pthread_t writer;
    int error = g_log.wake ? pthread_create(&writer, NULL, event_log_writer, NULL) : ENOMEM;
    if (error) {
        event_log_disable(error);
        return;
    }
    pthread_detach(writer);
    event_log_set_level(EVENT_LOG_ON);
    LOG_EVENT("start", .pid = getpid());
}
