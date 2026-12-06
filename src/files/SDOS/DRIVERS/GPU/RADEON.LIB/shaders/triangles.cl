/* GCN compute renderer. Each GPU lane owns one pixel and performs viewport
   conversion, triangle coverage, interpolation and depth selection itself. */
typedef unsigned uint4 __attribute__((vector_size(16)));
unsigned raw_load(uint4, unsigned, unsigned, unsigned)
    __asm__("llvm.amdgcn.raw.buffer.load.i32");
void raw_store(unsigned, uint4, unsigned, unsigned, unsigned)
    __asm__("llvm.amdgcn.raw.buffer.store.i32");
static float coord(uint4 triangles,unsigned at) {
    return (float)(int)raw_load(triangles,at,0,0)*(1.0f/65536.0f);
}
void render(uint4 surface,uint4 triangles,unsigned width,unsigned height,
            unsigned count,unsigned background,unsigned group_x,unsigned group_y,
            unsigned local_x) {
    unsigned x=group_x*64+local_x,y=group_y;
    if(x>=width || y>=height)return;
    float px=(float)x,py=(float)y,best=2.0f;
    unsigned color=background;
    for(unsigned i=0;i<count;i++) {
        unsigned at=i*40;
        float ax=(coord(triangles,at)+1.0f)*((float)width-1.0f)*0.5f;
        float ay=(1.0f-coord(triangles,at+4))*((float)height-1.0f)*0.5f;
        float az=coord(triangles,at+8);
        float bx=(coord(triangles,at+12)+1.0f)*((float)width-1.0f)*0.5f;
        float by=(1.0f-coord(triangles,at+16))*((float)height-1.0f)*0.5f;
        float bz=coord(triangles,at+20);
        float cx=(coord(triangles,at+24)+1.0f)*((float)width-1.0f)*0.5f;
        float cy=(1.0f-coord(triangles,at+28))*((float)height-1.0f)*0.5f;
        float cz=coord(triangles,at+32);
        float area=(cx-ax)*(by-ay)-(cy-ay)*(bx-ax);
        if(area==0.0f)continue;
        float wa=((px-bx)*(cy-by)-(py-by)*(cx-bx))/area;
        float wb=((px-cx)*(ay-cy)-(py-cy)*(ax-cx))/area;
        float wc=1.0f-wa-wb;
        float z=wa*az+wb*bz+wc*cz;
        if(wa>=0.0f && wb>=0.0f && wc>=0.0f && z>=-1.0f && z<=1.0f && z<best) {
            best=z;color=raw_load(triangles,at+36,0,0);
        }
    }
    raw_store(color,surface,(y*width+x)*4,0,0);
}
