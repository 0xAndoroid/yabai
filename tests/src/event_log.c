static bool log_argument(const char *wire, size_t length, unsigned index, NSString *expected, bool verbose)
{
    char message[length];
    memcpy(message, wire, length);
    uint64_t slot = atomic_load(&g_log.head);
    event_log_set_level(verbose ? EVENT_LOG_VERBOSE : EVENT_LOG_ON);
    event_log_command(message, length);
    handle_message(NULL, message);
    event_log_result();
    event_log_set_level(EVENT_LOG_OFF);
    NSArray *args = event_log_args(slot, event_log_slot(slot));
    return index < args.count && [args[index] isEqualToString:expected];
}

TEST_FUNC(event_log_privacy,
{
    @autoreleasepool {
        g_log.wake = dispatch_semaphore_create(0);
        table_init(&g_window_manager.application, 2, hash_wm, compare_wm);
        space_manager_set_label_for_space(&g_space_manager, 1, string_copy("--stack"));
        const char action[] = "signal\0--add\0event=window_created\0action=echo \"secret\"\n\0";
        const char rule[] = "rule\0--add\0title=private.*\0";
        char label[] = "space\0--label\0float\0";
        char *cursor = label;
        char *parsed = NULL;
        uint64_t slot = atomic_load(&g_log.head);
        event_log_set_level(EVENT_LOG_ON);
        event_log_command(label, sizeof(label));
        get_token(&cursor);
        get_token(&cursor);
        bool valid = parse_label(NULL, get_token(&cursor), LABEL_SPACE, &parsed);
        event_log_result();
        event_log_set_level(EVENT_LOG_OFF);
        NSArray *args = event_log_args(slot, event_log_slot(slot));
        TEST_CHECK(valid && args.count == 3 && [args[2] isEqualToString:@"<redacted>"], true);
        free(parsed);
        const char flag_label[] = "config\0--space\0--stack\0";
        const char invalid[] = "config\0event_log\0" "482918\0";
        const char target[] = "window\0--space\0float\0--focus\0";
        const char zoom[] = "window\0--toggle\0zoom-fullscreen\0";
        const char scratchpad[] = "window\0--toggle\0recent\0";
        TEST_CHECK(log_argument(action, sizeof(action), 3, @"<redacted>", false), true);
        TEST_CHECK(log_argument(action, sizeof(action), 3, @"action=echo \"secret\"\n", true), true);
        TEST_CHECK(log_argument(rule, sizeof(rule), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(flag_label, sizeof(flag_label), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(invalid, sizeof(invalid), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(target, sizeof(target), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(zoom, sizeof(zoom), 2, @"zoom-fullscreen", false), true);
        TEST_CHECK(log_argument(scratchpad, sizeof(scratchpad), 2, @"<redacted>", false), true);
        event_signal_remove_by_index(0);
        event_signal_remove_by_index(0);
        rule_remove_by_index(0);
        space_manager_remove_label_for_space(&g_space_manager, 1);
        table_free(&g_window_manager.application);
        dispatch_release(g_log.wake);
        g_log.wake = NULL;
    }
});
