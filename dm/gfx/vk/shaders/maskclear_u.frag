#version 450
// Masked clear for unsigned integer MRT attachments (gfx_vk_exec.c clear_masked).
layout(push_constant) uniform P { uvec4 c; float z; } p;
layout(location = 0) out uvec4 o0;
layout(location = 1) out uvec4 o1;
layout(location = 2) out uvec4 o2;
layout(location = 3) out uvec4 o3;
layout(location = 4) out uvec4 o4;
layout(location = 5) out uvec4 o5;
layout(location = 6) out uvec4 o6;
layout(location = 7) out uvec4 o7;
void main() {
    o0 = p.c; o1 = p.c; o2 = p.c; o3 = p.c;
    o4 = p.c; o5 = p.c; o6 = p.c; o7 = p.c;
}
