#version 450
// Port of upstream dm/gfx/msl/present.metal: crop + separable tent minification + optional PQ->SDR (BT.2020 -> BT.709).
layout(set = 0, binding = 0) uniform sampler2D u_tex;
layout(push_constant) uniform Crop {
    vec4 rect;    // xy = uv origin, zw = uv size (negative h for bottom-up)
    vec4 edge;    // xy = first texel center uv, zw = last texel center uv
    vec4 params;  // x = paper_white_nits, y = mode (0=SDR, 1=PQ->SDR), z = force_tent (0=minify only, 1=always), w = spare
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_col;

const float MINIFY_SCALE_MAX = 3.0;
const float PQ_M1 = 2610.0 / 16384.0;
const float PQ_M2 = 2523.0 / 4096.0 * 128.0;
const float PQ_C1 = 3424.0 / 4096.0;
const float PQ_C2 = 2413.0 / 4096.0 * 32.0;
const float PQ_C3 = 2392.0 / 4096.0 * 32.0;
const mat3 M_BT2020_TO_BT709 = mat3(
    vec3(1.6604910, -0.1245505, -0.0181508),
    vec3(-0.5876411, 1.1328999, -0.1005789),
    vec3(-0.0728499, -0.0083494, 1.1187297)
);

float tent(float x) { return max(1.0 - abs(x), 0.0); }
float minify_pair(int a, int last, float p, float s, float lo, float hi, float inv_size, out float pos) {
    float wa = tent((float(a) + 0.5 - p) / s);
    float wb = a + 1 <= last ? tent((float(a) + 1.5 - p) / s) : 0.0;
    float w = wa + wb;
    pos = clamp(float(a) + 0.5 + (w > 1e-6 ? wb / w : 0.5), lo, hi) * inv_size;
    return w;
}
void minify_axis(float stepv, float p, float lo, float hi, float inv_size, out vec3 pos, out vec3 wgt) {
    if (stepv < 1.001) { pos = vec3(clamp(p, lo, hi) * inv_size, 0.0, 0.0); wgt = vec3(1.0, 0.0, 0.0); return; }
    float s = min(stepv, MINIFY_SCALE_MAX);
    int i0 = int(floor(p - 0.5 - s)) + 1;
    int last = min(int(ceil(p - 0.5 + s)) - 1, i0 + 5);
    float p0 = 0.0, p1 = 0.0, p2 = 0.0;
    float w0 = minify_pair(i0, last, p, s, lo, hi, inv_size, p0);
    float w1 = i0 + 2 <= last ? minify_pair(i0 + 2, last, p, s, lo, hi, inv_size, p1) : 0.0;
    float w2 = i0 + 4 <= last ? minify_pair(i0 + 4, last, p, s, lo, hi, inv_size, p2) : 0.0;
    float wsum = w0 + w1 + w2;
    if (wsum <= 1e-6) { pos = vec3(clamp(p, lo, hi) * inv_size, 0.0, 0.0); wgt = vec3(1.0, 0.0, 0.0); return; }
    pos = vec3(p0, p1, p2);
    wgt = vec3(w0, w1, w2) / wsum;
}
vec4 sample_row(vec3 px, vec3 wx, float py) {
    vec4 r = wx.x * texture(u_tex, vec2(px.x, py));
    if (wx.y > 0.0) r += wx.y * texture(u_tex, vec2(px.y, py));
    if (wx.z > 0.0) r += wx.z * texture(u_tex, vec2(px.z, py));
    return r;
}
vec3 pq_eotf(vec3 pq) {
    vec3 e = pow(max(pq, vec3(0.0)), vec3(1.0 / PQ_M2));
    return 10000.0 * pow(max(e - PQ_C1, vec3(0.0)) / max(PQ_C2 - PQ_C3 * e, vec3(1e-20)), vec3(1.0 / PQ_M1));
}
vec3 srgb_oetf(vec3 l) {
    vec3 lo = l * 12.92;
    vec3 hi = 1.055 * pow(max(l, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(hi, lo, vec3(lessThanEqual(l, vec3(0.0031308))));
}

void main() {
    vec2 uv = v_uv * pc.rect.zw + pc.rect.xy;
    vec2 size = vec2(textureSize(u_tex, 0));
    vec2 stepv = abs(vec2(dFdx(uv.x), dFdy(uv.y))) * size;
    vec2 lo_uv = min(pc.edge.xy, pc.edge.zw), hi_uv = max(pc.edge.xy, pc.edge.zw);
    vec3 rgb;
    if (stepv.x < 1.001 && stepv.y < 1.001) {
        rgb = texture(u_tex, clamp(uv, lo_uv, hi_uv)).rgb;
    } else {
        vec2 inv_size = 1.0 / size, p = uv * size;
        vec2 lo = lo_uv * size, hi = hi_uv * size;
        vec3 px, wx, py, wy;
        minify_axis(stepv.x, p.x, lo.x, hi.x, inv_size.x, px, wx);
        minify_axis(stepv.y, p.y, lo.y, hi.y, inv_size.y, py, wy);
        vec4 sum = wy.x * sample_row(px, wx, py.x);
        if (wy.y > 0.0) sum += wy.y * sample_row(px, wx, py.y);
        if (wy.z > 0.0) sum += wy.z * sample_row(px, wx, py.z);
        rgb = sum.rgb;
    }
    if (pc.params.y > 0.5) {
        float pw = pc.params.x > 1.0 ? pc.params.x : 203.0;
        rgb = srgb_oetf(clamp(M_BT2020_TO_BT709 * (pq_eotf(rgb) / pw), 0.0, 1.0));
    }
    o_col = vec4(rgb, 1.0);
}
