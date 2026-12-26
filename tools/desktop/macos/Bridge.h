// Main-thread only. The returned JSON is borrowed until the next call.
// Pass NULL to poll workers. Returns NULL when the view is unchanged.
const char *z7_event(const char *input);
