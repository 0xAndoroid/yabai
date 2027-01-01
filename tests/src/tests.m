unsigned char __src_osax_payload[1];
unsigned int __src_osax_payload_len;
unsigned char __src_osax_loader[1];
unsigned int __src_osax_loader_len;

#include "../../src/manifest.m"

#define TEST_SIG(name) bool test_##name(void)
typedef TEST_SIG(function);

#define TEST_FUNC(name, code) static TEST_SIG(name) { char *test_name = #name; bool result = true; {code} return result; }
#define TEST_CHECK(r, e) if ((r) != (e)) { printf("                   \e[1;33m%s\e[m\e[1;31m#%d %s == %s\e[m \e[1;31m(%d == %d)\e[m\n", test_name, __LINE__, #r, #e, r, e); result = false; }

#include "area.c"
#include "event_log.c"

TEST_FUNC(view_zoom_layer,
{
    struct window_node root = {0};
    struct view view = { .root = &root };
    struct window second = { .id = 2 };
    table_init(&g_window_manager.window, 2, hash_wm, compare_wm);
    root.window_list[0] = root.window_order[0] = 1;
    root.window_count = 1;
    root.zoom = &root;
    view_update_layer(&view, false);
    TEST_CHECK(view.auto_layer, LAYER_NORMAL);

    bool persist = g_space_manager.window_zoom_persist;
    g_space_manager.window_zoom_persist = true;
    window_node_split(&view, &root, &second);
    g_space_manager.window_zoom_persist = persist;

    TEST_CHECK(view.auto_layer, LAYER_BELOW);
    root.left->zoom = root.right->zoom = &root;
    view_update_layer(&view, false);
    TEST_CHECK(view.auto_layer, LAYER_NORMAL);
    root.left->zoom = NULL;
    view_update_layer(&view, false);
    TEST_CHECK(view.auto_layer, LAYER_NORMAL);
    window_node_swap_window_list(&view, root.left, &view, root.right);
    TEST_CHECK(view.auto_layer, LAYER_BELOW);
    table_free(&g_window_manager.window);
    free(root.left);
    free(root.right);
});

TEST_FUNC(menu_focus_mode,
{
    struct application app = { .pid = 1 };
    struct application other = { .pid = 2 };
    struct application busy = { .pid = 3 };
    app.notification = other.notification = 1 << AX_APPLICATION_WINDOW_MENU_CLOSED_INDEX;
    busy.notification = 1 << AX_APPLICATION_WINDOW_MENU_OPENED_INDEX;
    table_init(&g_window_manager.application, 4, hash_wm, compare_wm);
    window_manager_add_application(&g_window_manager, &app);
    window_manager_add_application(&g_window_manager, &other);
    window_manager_add_application(&g_window_manager, &busy);
    enum ffm_mode saved = g_window_manager.ffm_mode;

    EVENT_HANDLER_MENU_OPENED((void *)(intptr_t) busy.pid, 0);
    TEST_CHECK(open_menu_count, 0);

    g_window_manager.ffm_mode = FFM_AUTOFOCUS;
    EVENT_HANDLER_MENU_OPENED((void *)(intptr_t) app.pid, 0);
    g_window_manager.ffm_mode = FFM_DISABLED;
    EVENT_HANDLER_MENU_CLOSED((void *)(intptr_t) app.pid, 0);
    TEST_CHECK(g_window_manager.ffm_mode, FFM_DISABLED);

    EVENT_HANDLER_MENU_OPENED((void *)(intptr_t) app.pid, 0);
    EVENT_HANDLER_MENU_OPENED((void *)(intptr_t) app.pid, 0);
    EVENT_HANDLER_MENU_OPENED((void *)(intptr_t) other.pid, 0);
    close_application_menus(&app);
    EVENT_HANDLER_MENU_CLOSED((void *)(intptr_t) app.pid, 0);
    TEST_CHECK(open_menu_count, 1);
    EVENT_HANDLER_MENU_CLOSED((void *)(intptr_t) other.pid, 0);
    TEST_CHECK(open_menu_count, 0);

    g_window_manager.ffm_mode = saved;
    table_free(&g_window_manager.application);
});

TEST_FUNC(release_in_app_expose,
{
    struct window window = { .id = 1 };
    g_mouse_state.window = &window;
    g_mouse_state.current_action = MOUSE_MODE_MOVE;
    g_mission_control_mode = MISSION_CONTROL_MODE_SHOW_FRONT_WINDOWS;
    CGEventRef up = CGEventCreateMouseEvent(NULL, kCGEventLeftMouseUp, CGPointZero, kCGMouseButtonLeft);
    EVENT_HANDLER_MOUSE_UP(up, 1);
    g_mission_control_mode = MISSION_CONTROL_MODE_INACTIVE;
    TEST_CHECK(g_mouse_state.window == NULL, true);
    TEST_CHECK(g_mouse_state.current_action, MOUSE_MODE_NONE);
});

TEST_FUNC(floating_display_frame,
{
    CGRect src = CGRectMake(-1920, 30, 1920, 1040);
    CGRect dst = CGRectMake(0, 60, 1280, 740);
    CGRect translated = window_manager_floating_frame(CGRectMake(-1800, 90, 400, 300), src, dst);
    TEST_CHECK(CGRectEqualToRect(translated, CGRectMake(120, 120, 400, 300)), true);

    CGRect clipped = window_manager_floating_frame(CGRectMake(-420, 650, 400, 300), src, dst);
    TEST_CHECK(CGRectEqualToRect(clipped, CGRectMake(880, 500, 400, 300)), true);

    CGRect oversized = window_manager_floating_frame(src, src, dst);
    TEST_CHECK(CGRectEqualToRect(oversized, dst), true);
});

TEST_FUNC(zoom_through_collapse_and_split,
{
    struct window_node root = {0};
    struct view view = { .root = &root };
    view.layout = VIEW_BSP;
    struct window a = { .id = 1 };
    struct window b = { .id = 2 };
    struct window c = { .id = 3 };
    table_init(&g_window_manager.window, 4, hash_wm, compare_wm);
    bool persist = g_space_manager.window_zoom_persist;
    g_space_manager.window_zoom_persist = true;

    view_add_window_node(&view, &a);
    view_add_window_node_with_insertion_point(&view, &b, a.id);
    view_add_window_node_with_insertion_point(&view, &c, a.id);
    struct window_node *tile = view_find_window_node(&view, a.id);
    tile->zoom = &root;
    view_remove_window_node(&view, &c);
    view_add_window_node_with_insertion_point(&view, &c, a.id);
    tile = view_find_window_node(&view, a.id);
    TEST_CHECK(tile->zoom == &root, true);

    tile->zoom = tile->parent;
    tile->zoom_parent = true;
    view_remove_window_node(&view, &c);
    view_add_window_node_with_insertion_point(&view, &c, a.id);
    tile = view_find_window_node(&view, a.id);
    TEST_CHECK(tile->zoom == tile->parent, true);
    view_remove_window_node(&view, &c);
    view_remove_window_node(&view, &b);
    table_free(&g_window_manager.window);
    g_space_manager.window_zoom_persist = persist;
});

TEST_FUNC(zoom_lone_after_collapse,
{
    struct window_node root = {0};
    struct view view = { .root = &root };
    view.sid = UINT64_MAX;
    view.layout = VIEW_BSP;
    struct window a = { .id = 1 };
    struct window b = { .id = 2 };
    table_init(&g_window_manager.window, 4, hash_wm, compare_wm);
    table_init(&g_window_manager.managed_window, 4, hash_wm, compare_wm);
    table_add(&g_window_manager.managed_window, &a.id, &view);
    bool persist = g_space_manager.window_zoom_persist;
    g_space_manager.window_zoom_persist = true;

    view_add_window_node(&view, &a);
    view_add_window_node_with_insertion_point(&view, &b, a.id);
    window_manager_toggle_window_zoom_fullscreen(&g_window_manager, &a);
    TEST_CHECK(view.auto_layer, LAYER_NORMAL);
    view_remove_window_node(&view, &b);
    TEST_CHECK(root.zoom == NULL, true);
    TEST_CHECK(view.auto_layer, LAYER_BELOW);

    for (int press = 0; press < 2; ++press) {
        window_manager_toggle_window_zoom_fullscreen(&g_window_manager, &a);
        TEST_CHECK(root.zoom == &root, true);
        TEST_CHECK(view.auto_layer, LAYER_NORMAL);
    }
    view_add_window_node_with_insertion_point(&view, &b, a.id);
    TEST_CHECK(view.auto_layer, LAYER_BELOW);
    view_remove_window_node(&view, &b);

    g_space_manager.window_zoom_persist = persist;
    table_free(&g_window_manager.managed_window);
    table_free(&g_window_manager.window);
});

#define TEST_ENTRY(name) { #name, test_##name },
#define TEST_LIST                                              \
    TEST_ENTRY(display_area_is_in_direction)                   \
    TEST_ENTRY(event_log_privacy)                              \
    TEST_ENTRY(closest_display_in_direction)                   \
    TEST_ENTRY(view_zoom_layer)                                \
    TEST_ENTRY(menu_focus_mode)                                \
    TEST_ENTRY(release_in_app_expose)                          \
    TEST_ENTRY(floating_display_frame)                         \
    TEST_ENTRY(zoom_through_collapse_and_split)                \
    TEST_ENTRY(zoom_lone_after_collapse)

static struct {
    char *name;
    test_function *func;
} tests[] = {
    TEST_LIST
};

int main(int argc, char **argv)
{
    int succeeded = 0;
    int failed = 0;
    int total = array_count(tests);
    printf("\e[1;34m -- Running %d tests\e[m\n\n", total);

    uint64_t cpu_freq  = read_cpu_freq();
    uint64_t begin_tsc = read_cpu_timer();

    for (int i = 0; i < total; ++i) {
        uint64_t tsc = read_cpu_timer();
        bool result = tests[i].func();
        double ms_elapsed = 1000.0 * (double)(read_cpu_timer() - tsc) / (double)cpu_freq;

        printf("(%0.4fms) %s \e[1;33m%s\e[m\n", ms_elapsed, result ? "\e[1;32msuccess\e[m" : " \e[1;31mfailed\e[m", tests[i].name);
        if (result) ++succeeded; else ++failed;
    }

    double ms_elapsed = 1000.0 * (double)(read_cpu_timer() - begin_tsc) / (double)cpu_freq;
    printf("\n\e[1;34m -- Completed (%0.4fms)\e[m\n", ms_elapsed);
    printf("\t%d \e[1;32msucceeded\e[m\n", succeeded);
    printf("\t%d \e[1;31mfailed\e[m\n", failed);
    printf("\t%d \e[1;33mtotal\e[m\n", total);

    return total == succeeded ? EXIT_SUCCESS : EXIT_FAILURE;
}
