// The program references neither this function nor the table, so the member is
// reachable only through the archive. Without GC the eager archive reader links
// it and loads the 4 KiB table; with GC the member is collected.
char gc_archive_blob[4096] = {1};

int gc_archive_unused(void) { return gc_archive_blob[0]; }
