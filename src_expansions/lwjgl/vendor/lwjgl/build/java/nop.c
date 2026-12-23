/* The functions of OpenGL 1.1 that gl.c leaves out: stencil, accumulation, evaluators,
   selection and feedback, raster positions and bitmaps, texture coordinate generation,
   clip planes, 1D textures. LWJGL only accepts OpenGL 1.1 when all of them exist, so
   they do, and do nothing. Their arguments stay unread; the caller cleans up. */
#define NOP(name) __attribute__((visibility("default"))) void gl##name(void) {}
/* required */
NOP(CopyTexSubImage1D) NOP(CopyTexImage1D) NOP(CopyPixels) NOP(ClipPlane) NOP(ClearStencil) NOP(DrawBuffer) NOP(GetClipPlane) NOP(InterleavedArrays) NOP(Hint)
NOP(GetTexEnviv) NOP(GetTexEnvfv) NOP(LogicOp) NOP(ReadBuffer) NOP(StencilFunc) NOP(TexImage1D) NOP(TexSubImage1D) NOP(TexEnviv) NOP(StencilOp) NOP(StencilMask)
/* only programs that use them need them */
NOP(Accum) NOP(ClearAccum) NOP(Bitmap) NOP(PrioritizeTextures) NOP(EvalPoint1) NOP(EvalPoint2) NOP(EvalMesh1) NOP(EvalMesh2) NOP(EvalCoord1f) NOP(EvalCoord1d) NOP(EvalCoord2f)
NOP(EvalCoord2d) NOP(EdgeFlagPointer) NOP(EdgeFlag) NOP(DrawPixels) NOP(FeedbackBuffer) NOP(GetPixelMapfv) NOP(GetPixelMapuiv) NOP(GetPixelMapusv) NOP(GetMaterialfv) NOP(GetMaterialiv)
NOP(GetMapfv) NOP(GetMapdv) NOP(GetMapiv) NOP(GetLightfv) NOP(GetLightiv) NOP(InitNames) NOP(GetTexGeniv) NOP(GetTexGenfv) NOP(GetTexGendv) NOP(GetPolygonStipple) NOP(Materialf)
NOP(Materiali) NOP(Materialiv) NOP(MapGrid1f) NOP(MapGrid1d) NOP(MapGrid2f) NOP(MapGrid2d) NOP(Map2f) NOP(Map2d) NOP(Map1f) NOP(Map1d) NOP(LoadName) NOP(LineStipple) NOP(LightModelf)
NOP(LightModeli) NOP(LightModeliv) NOP(Lightf) NOP(Lighti) NOP(Lightiv) NOP(PolygonStipple) NOP(PixelZoom) NOP(PixelTransferf) NOP(PixelTransferi) NOP(PixelMapfv) NOP(PixelMapuiv)
NOP(PixelMapusv) NOP(PassThrough) NOP(SelectBuffer) NOP(RasterPos2f) NOP(RasterPos2d) NOP(RasterPos2i) NOP(RasterPos3f) NOP(RasterPos3d) NOP(RasterPos3i) NOP(RasterPos4f) NOP(RasterPos4d)
NOP(RasterPos4i) NOP(PushName) NOP(PopName) NOP(TexGenf) NOP(TexGend) NOP(TexGenfv) NOP(TexGendv) NOP(TexGeni) NOP(TexGeniv)
