#version 450
// Clear of selected channels / MRT slot (gfx_vk_exec.c clear_masked): full-screen triangle cut by scissor.
layout(push_constant) uniform P { vec4 c; float z; } p;
void main() {
    vec2 pos = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) * 4.0 - 1.0;
    gl_Position = vec4(pos, p.z, 1.0);
}
