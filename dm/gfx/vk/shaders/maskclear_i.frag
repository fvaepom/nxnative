#version 450
// Masked clear for signed integer MRT attachments (gfx_vk_exec.c clear_masked).
layout(push_constant) uniform P { ivec4 c; float z; } p;
layout(location = 0) out ivec4 o0;
layout(location = 1) out ivec4 o1;
layout(location = 2) out ivec4 o2;
layout(location = 3) out ivec4 o3;
layout(location = 4) out ivec4 o4;
layout(location = 5) out ivec4 o5;
layout(location = 6) out ivec4 o6;
layout(location = 7) out ivec4 o7;
void main() {
    o0 = p.c; o1 = p.c; o2 = p.c; o3 = p.c;
    o4 = p.c; o5 = p.c; o6 = p.c; o7 = p.c;
}
