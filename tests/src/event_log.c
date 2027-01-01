static bool log_argument(const char *wire, size_t length, unsigned index, NSString *expected, bool verbose)
{
    struct log_record *record = event_log_slot(0);
    record->verbose = verbose;
    record->command_size = length;
    memcpy(record->command, wire, length);
    NSArray *args = event_log_args(0, record);
    return index < args.count && [args[index] isEqualToString:expected];
}

TEST_FUNC(event_log_privacy,
{
    @autoreleasepool {
        const char action[] = "signal\0--add\0event=window_created\0action=echo \"secret\"\n\0";
        const char rule[] = "rule\0--add\0title=private.*\0";
        const char label[] = "space\0--label\0float\0";
        const char target[] = "window\0--space\0float\0--focus\0";
        const char zoom[] = "window\0--toggle\0zoom-fullscreen\0";
        const char scratchpad[] = "window\0--toggle\0recent\0";
        TEST_CHECK(log_argument(action, sizeof(action), 3, @"<redacted>", false), true);
        TEST_CHECK(log_argument(action, sizeof(action), 3, @"action=echo \"secret\"\n", true), true);
        TEST_CHECK(log_argument(rule, sizeof(rule), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(label, sizeof(label), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(target, sizeof(target), 2, @"<redacted>", false), true);
        TEST_CHECK(log_argument(zoom, sizeof(zoom), 2, @"zoom-fullscreen", false), true);
        TEST_CHECK(log_argument(scratchpad, sizeof(scratchpad), 2, @"<redacted>", false), true);
    }
});
