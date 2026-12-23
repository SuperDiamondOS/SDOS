/* The functions of OpenGL that gl.c leaves out: accumulation, evaluators, selection and
   feedback, stipples, pixel maps. LWJGL only accepts a version of OpenGL when all of its functions exist, so
   they do, and do nothing. Their arguments stay unread; the caller cleans up. */
#define NOP(name) __attribute__((visibility("default"))) void gl##name(void) {}
/* required */
NOP(Hint)

/* only programs that use them need them */
NOP(Accum) NOP(ClearAccum) NOP(PrioritizeTextures) NOP(EvalPoint1) NOP(EvalPoint2) NOP(EvalMesh1) NOP(EvalMesh2) NOP(EvalCoord1f) NOP(EvalCoord1d) NOP(EvalCoord2f)
NOP(EvalCoord2d) NOP(EdgeFlagPointer) NOP(EdgeFlag) NOP(FeedbackBuffer) NOP(GetPixelMapfv) NOP(GetPixelMapuiv) NOP(GetPixelMapusv) 
NOP(GetMapfv) NOP(GetMapdv) NOP(GetMapiv) NOP(InitNames) NOP(GetPolygonStipple) 
NOP(MapGrid1f) NOP(MapGrid1d) NOP(MapGrid2f) NOP(MapGrid2d) NOP(Map2f) NOP(Map2d) NOP(Map1f) NOP(Map1d) NOP(LoadName) NOP(LineStipple) 
NOP(PolygonStipple) NOP(PixelTransferf) NOP(PixelTransferi) NOP(PixelMapfv) NOP(PixelMapuiv)
NOP(PixelMapusv) NOP(PassThrough) NOP(SelectBuffer) 
NOP(PushName) NOP(PopName) 
