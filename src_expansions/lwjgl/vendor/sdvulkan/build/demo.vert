#version 460
/* three_d: a large cube and a ring of small ones, each an instance; else squares that bounce. */
layout(location = 0) in vec3 pos;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(set = 0, binding = 0) uniform Scene { mat4 view; vec4 sun; } scene;
layout(push_constant) uniform Now { float time; int three_d; } now;
layout(location = 0) out vec4 color;
layout(location = 1) out vec2 at;
mat3 turn(float a, float b) { float s = sin(a), c = cos(a), t = sin(b), d = cos(b); return mat3(c, 0, -s, 0, 1, 0, s, 0, c) * mat3(1, 0, 0, 0, d, t, 0, -t, d); }
void main() {
    int i = gl_InstanceIndex; float n = float(i); at = uv;
    if (now.three_d != 0) {
        mat3 m = turn(now.time * (i == 0 ? 0.7 : 1.9) + n, now.time * 0.45 + n * 0.8); vec3 p = m * pos * (i == 0 ? 0.8 : 0.22), way = m * normal;
        if (i > 0) { float a = now.time * 0.5 + n * 6.2831853 / 12.0; p += vec3(cos(a) * 1.9, sin(a * 2.0) * 0.35, sin(a) * 1.9); }
        gl_Position = scene.view * vec4(p, 1.0); float light = 0.35 + 0.65 * max(dot(way, scene.sun.xyz), 0.0);
        vec3 paint = i == 0 ? vec3(1.0) : 0.6 + 0.4 * cos(vec3(0.0, 2.1, 4.2) + n); color = vec4(paint * light, 1.0);
    } else {
        vec2 way = vec2(0.31 + 0.017 * n, 0.23 + 0.029 * mod(n * 7.0, 11.0)), p = abs(mod(way * now.time + vec2(n * 0.37, n * 0.61), 2.0) - 1.0) * 2.0 - 1.0; float size = 0.09 + 0.012 * mod(n, 7.0);
        gl_Position = vec4(p * 0.85 + pos.xy * vec2(size * 0.625, size), 0.5, 1.0); color = vec4(0.6 + 0.4 * cos(vec3(0.0, 2.1, 4.2) + n * 0.7), 0.75);
    }
}
