#ifndef SDOS_SCREENREC_OPTIONS_H
#define SDOS_SCREENREC_OPTIONS_H
struct RecOptions {
    char path[512];
    unsigned fps, seconds, delay, width, scale, max_mib;
    int foreground, overwrite;
};
int rec_options(const char*,struct RecOptions*);
int rec_dimensions(unsigned,unsigned,const struct RecOptions*,unsigned*,unsigned*);
unsigned rec_delay(unsigned elapsed,unsigned* remainder);
#endif
