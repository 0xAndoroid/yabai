#ifndef EVENT_LOG_H
#define EVENT_LOG_H

enum event_log_level { EVENT_LOG_OFF, EVENT_LOG_ON, EVENT_LOG_VERBOSE };

// Strings here must be literals or __func__. Borrowed app, title and command
// data are copied separately before the event handler can release them.
struct event_log_fields
{
    const char *kind, *reason, *result, *key;
    int64_t value;
    uint64_t sid, from_sid;
    uint32_t wid, did, other_wid;
    pid_t pid;
    bool geometry;
    CGRect frame;
};

static enum event_log_level event_log_level(void);
static int event_log_set_level(enum event_log_level level);
static void event_log_begin(int major, int minor, int patch);
static void event_log_push(struct event_log_fields fields, struct window *window, struct application *application);
static void event_log_order(uint64_t sid, const uint32_t *list, int count);
static void event_log_command(const char *message, size_t size);
static void event_log_token(const char *text, size_t length);
static void event_log_accept(const char *text, size_t length);
static void event_log_failure(const char *format);
static void event_log_result(void);

#define LOG_VALUE(k, v) .key = (k), .value = (v)
#define LOG_FRAME(f) .geometry = true, .frame = (f)
#define LOG_EVENT(kind_, ...) do { if (event_log_level()) event_log_push((struct event_log_fields){ .kind = (kind_), __VA_ARGS__ }, NULL, NULL); } while (0)
#define LOG_WINDOW(kind_, w, ...) do { if (event_log_level()) event_log_push((struct event_log_fields){ .kind = (kind_), __VA_ARGS__ }, (w), NULL); } while (0)
#define LOG_APP(kind_, a, ...) do { if (event_log_level()) event_log_push((struct event_log_fields){ .kind = (kind_), __VA_ARGS__ }, NULL, (a)); } while (0)
#define LOG_IGNORED(id_, why) do { if (event_log_level() == EVENT_LOG_VERBOSE) LOG_EVENT("ignored", .wid = (id_), .reason = (why), .result = __func__); } while (0)

#endif
