// Simulate display sleep without changing the host displays.
#include <Cocoa/Cocoa.h>

#define CGGetActiveDisplayList test_active_displays
#define SLSCopyManagedDisplays test_managed_displays
#define SLSCopyManagedDisplaySpaces test_display_spaces
#define CGDisplayCreateUUIDFromDisplayID test_display_uuid
#define CGDisplayGetDisplayIDFromUUID test_display_id

static CGError test_active_displays(uint32_t max, CGDirectDisplayID *list, uint32_t *count)
{
    *count = 0;
    return kCGErrorSuccess;
}

static NSString *uuid = @"12345678-1234-1234-1234-123456789012";
static uint32_t test_display_id(CFUUIDRef value) { return 7; }
CFUUIDRef test_display_uuid(uint32_t did) { return CFUUIDCreateFromString(NULL, (CFStringRef) uuid); }

static bool connected;
CFArrayRef test_managed_displays(int cid)
{
    return (CFArrayRef) [(connected ? @[uuid] : @[]) retain];
}

CFArrayRef test_display_spaces(int cid)
{
    return (CFArrayRef) [@[@{@"Display Identifier": uuid, @"Spaces": @[@{@"id64": @42LL}, @{@"id64": @43LL}]}] retain];
}

unsigned char __src_osax_payload[1], __src_osax_loader[1];
unsigned int __src_osax_payload_len, __src_osax_loader_len;
#include "../../src/manifest.m"

static bool check_query(bool (*query)(FILE *, uint64_t), uint64_t flags, NSArray *expected)
{
    char *bytes = NULL;
    size_t length = 0;
    FILE *stream = open_memstream(&bytes, &length);
    bool ok = query(stream, flags);
    fclose(stream);
    NSData *data = [NSData dataWithBytesNoCopy:bytes length:length freeWhenDone:YES];
    id actual = [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL];
    if (ok && [actual isEqual:expected]) return true;
    fprintf(stderr, "expected %s, got %s\n", expected.description.UTF8String, bytes);
    return false;
}

int main(void)
{
    @autoreleasepool {
        if (!ts_init(KILOBYTES(64))) return 1;
        table_init(&g_space_manager.view, 4, hash_view, compare_view);
        struct view view = { .sid = 42 };
        table_add(&g_space_manager.view, &view.sid, &view);
        bool ok = check_query(display_manager_query_displays, DISPLAY_PROPERTY_ID, @[]);
        ok &= check_query(space_manager_query_spaces_for_displays, SPACE_PROPERTY_ID, @[]);
        connected = true;
        ok &= check_query(display_manager_query_displays, DISPLAY_PROPERTY_ID, @[@{@"id": @7}]);
        // The last Space has no view yet; it must not leave a trailing comma.
        ok &= check_query(space_manager_query_spaces_for_displays, SPACE_PROPERTY_ID, @[@{@"id": @42}]);
        table_free(&g_space_manager.view);
        return ok ? 0 : 1;
    }
}
