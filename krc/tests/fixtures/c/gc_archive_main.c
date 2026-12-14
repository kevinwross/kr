// Archive-input probe for --gc-sections: the archive holds one used and one
// unused member. `krld` reads every archive member eagerly, so without GC the
// unused member is linked (the map names gc_archive_unused and the image carries
// its 4 KiB table); with GC only the referenced member survives.
int gc_archive_used(void);

int main(void) { return gc_archive_used() == 42 ? 42 : 1; }
