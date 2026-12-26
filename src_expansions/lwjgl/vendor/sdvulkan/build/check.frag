#version 460
layout(location = 0) in vec4 c;
layout(location = 1) in vec2 t;
layout(set = 0, binding = 1) uniform sampler2D s;
layout(set = 1, binding = 2) uniform texture2D i;
layout(set = 1, binding = 3) uniform sampler n;
layout(push_constant) uniform Q { vec4 tint; int mode; } q;
layout(location = 0) out vec4 o;
void main() {
    if (q.mode == 1) o = texture(s, t); else if (q.mode == 3) o = texture(sampler2D(i, n), t); else o = c;
    if (o.a < 0.01) discard;
}
