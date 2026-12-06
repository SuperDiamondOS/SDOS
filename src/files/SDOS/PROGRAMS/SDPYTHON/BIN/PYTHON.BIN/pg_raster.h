#ifndef SDPY_PG_RASTER_H
#define SDPY_PG_RASTER_H
struct PgRect { int x, y, w, h; };
struct PgRaster { unsigned char* pixels; int w, h, key; };
unsigned char pg_rgb(unsigned r, unsigned g, unsigned b);
void pg_unpack(unsigned char color, int rgb[3]);
struct PgRect pg_clip(struct PgRect a, struct PgRect b);
struct PgRect pg_fill(struct PgRaster*, struct PgRect, unsigned char);
struct PgRect pg_blit(struct PgRaster*, const struct PgRaster*, int, int, struct PgRect);
void pg_line(struct PgRaster*, int, int, int, int, unsigned char, int);
void pg_circle(struct PgRaster*, int, int, int, unsigned char, int);
#endif
