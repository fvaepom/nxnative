#version 450
// Port of upstream dm/gfx/msl/present.metal vertex stage.
layout(location = 0) out vec2 v_uv;
void main() {
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * vec2(2.0, -2.0) + vec2(-1.0, 1.0), 0.0, 1.0);
    v_uv = uv;
}
