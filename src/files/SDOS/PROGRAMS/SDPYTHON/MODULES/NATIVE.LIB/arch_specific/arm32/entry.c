#include "native.h"
static int double_value(unsigned count,const struct SdpyValue* args,
                        struct SdpyValue* result,const char** error) {
    (void)error;
    if(count!=1 || args[0].type!=SDPY_INT || args[0].integer>1073741823 || args[0].integer< -1073741824)return 1;
    *result=(struct SdpyValue){.type=SDPY_INT,.integer=args[0].integer*2};return 0;
}
static const struct SdpyExport exports[]={{"double_value",double_value}};
static const struct SdpyModule module={SDPY_NATIVE_MAGIC,1,sizeof(struct SdpyModule),1,exports};
const struct SdpyModule* sdpython_module(void) {return &module;}
