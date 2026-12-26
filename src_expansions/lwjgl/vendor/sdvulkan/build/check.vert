#version 460
layout(location = 0) in vec3 pos;
layout(location = 1) in vec4 color;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec2 shift;
layout(set = 0, binding = 0) uniform U { mat4 m; vec4 plus; } u;
layout(push_constant) uniform Q { vec4 tint; int mode; } q;
layout(location = 0) out vec4 c;
layout(location = 1) out vec2 t;
void main() {
    gl_Position = u.m * vec4(pos + vec3(shift, 0.0), 1.0) + u.plus;
    c = color * q.tint; t = uv;
    if (q.mode == 2) c = vec4(float(gl_InstanceIndex) / 8.0, float(gl_VertexIndex) / 16.0, float(gl_BaseInstance) / 8.0, 1.0);
    if (q.mode == 3) { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2); gl_Position = vec4(p * 2.0 - 1.0, 0.5, 1.0); t = p; }
}
