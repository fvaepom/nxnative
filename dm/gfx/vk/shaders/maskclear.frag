#version 450
// Clear colour of a masked clear (gfx_vk_exec.c clear_masked): float MRT slots 0..7; colorWriteMask selects target & channels.
layout(push_constant) uniform P { vec4 c; float z; } p;
layout(location = 0) out vec4 o0;
layout(location = 1) out vec4 o1;
layout(location = 2) out vec4 o2;
layout(location = 3) out vec4 o3;
layout(location = 4) out vec4 o4;
layout(location = 5) out vec4 o5;
layout(location = 6) out vec4 o6;
layout(location = 7) out vec4 o7;
void main() {
    o0 = p.c; o1 = p.c; o2 = p.c; o3 = p.c;
    o4 = p.c; o5 = p.c; o6 = p.c; o7 = p.c;
}
