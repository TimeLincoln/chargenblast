// The retro filters on the GPU (filters.c's job before: post_filter.c on the CPU). Shared by the OpenGL and Vulkan backends; each
// puts its own header before this (uv, color, tex, p0, p1, p2). The scaler works on the game's own 640 x 480 pixels, taken from the
// picture the game was drawn in (at any size); its result is on a 1280 x 960 grid, on which the scanlines and the mask lie too.
//   p0: scaler (0 off, 1 sharp, 2 2xSaI, 3 xBR), scanline darkness (0 to 1), scanline size (1 to 3), mask strength (0 to 1)
//   p1: curve (0 flat, up to 0.28), the picture's width and height in the texture's pixels, 0
//   p2: 1 / the texture's width, 1 / its height, 0, 0

vec3 G(vec2 g)                         // a game pixel's colour, 0 to 255
{
    g = clamp(floor(g), vec2(0.0), vec2(639.0, 479.0));
    return texture(tex, (g + 0.5) * p1.yz / vec2(640.0, 480.0) * p2.xy).rgb * 255.0;
}

float dist(vec3 a, vec3 b)             // how far apart two colours look: the "redmean" weighting
{
    float rm = (a.r + b.r) * 0.5;
    vec3 d = a - b;
    return (512.0 + rm) * d.r * d.r / 256.0 + 4.0 * d.g * d.g + (767.0 - rm) * d.b * d.b / 256.0;
}

vec3 xbr(vec2 g, vec2 s)               // the corner of game pixel g toward s (each 1 or -1)
{
    vec3 E = G(g), F = G(g + vec2(s.x, 0.0)), H = G(g + vec2(0.0, s.y));
    if (dist(E, F) < 600.0 || dist(E, H) < 600.0)
        return E;
    vec3 C = G(g + vec2(s.x, -s.y)), Gg = G(g + vec2(-s.x, s.y)), I = G(g + s);
    vec3 B = G(g + vec2(0.0, -s.y)), D = G(g + vec2(-s.x, 0.0));
    vec3 F4 = G(g + vec2(2.0 * s.x, 0.0)), H5 = G(g + vec2(0.0, 2.0 * s.y));
    vec3 I4 = G(g + vec2(2.0 * s.x, s.y)), I5 = G(g + vec2(s.x, 2.0 * s.y));
    float e = dist(E, C) + dist(E, Gg) + dist(I, F4) + dist(I, H5) + 4.0 * dist(H, F);
    float i = dist(H, D) + dist(H, I5) + dist(F, I4) + dist(F, B) + 4.0 * dist(E, I);
    if (e >= i)
        return E;
    return mix(E, dist(E, F) <= dist(E, H) ? F : H, e * 2.0 <= i ? 0.75 : 0.5);
}

bool eq(vec3 a, vec3 b) { return all(lessThan(abs(a - b), vec3(0.5))); }
vec3 mix2(vec3 a, vec3 b) { return floor((a + b) * 0.5); }
vec3 mix4(vec3 a, vec3 b, vec3 c, vec3 d) { return floor((a + b + c + d) * 0.25); }

int sai_one(vec3 a, vec3 b, vec3 c, vec3 d)
{
    int x = 0, y = 0, r = 0;
    if (eq(a, c)) x++; else if (eq(b, c)) y++;
    if (eq(a, d)) x++; else if (eq(b, d)) y++;
    if (x <= 1) r++;
    if (y <= 1) r--;
    return r;
}
int sai_two(vec3 a, vec3 b, vec3 c, vec3 d) { return -sai_one(a, b, c, d); }

vec3 sai(vec2 g, vec2 corner)          // 2xSaI: game pixel g's four, corner (0 or 1, 0 or 1) of them
{
    vec3 A = floor(G(g) + 0.5);
    if (corner.x < 0.5 && corner.y < 0.5)
        return A;
    vec3 I = floor(G(g + vec2(-1.0, -1.0)) + 0.5), E = floor(G(g + vec2(0.0, -1.0)) + 0.5);
    vec3 F = floor(G(g + vec2(1.0, -1.0)) + 0.5), J = floor(G(g + vec2(2.0, -1.0)) + 0.5);
    vec3 Gg = floor(G(g + vec2(-1.0, 0.0)) + 0.5), B = floor(G(g + vec2(1.0, 0.0)) + 0.5), K = floor(G(g + vec2(2.0, 0.0)) + 0.5);
    vec3 H = floor(G(g + vec2(-1.0, 1.0)) + 0.5), C = floor(G(g + vec2(0.0, 1.0)) + 0.5);
    vec3 D = floor(G(g + vec2(1.0, 1.0)) + 0.5), L = floor(G(g + vec2(2.0, 1.0)) + 0.5);
    vec3 M = floor(G(g + vec2(-1.0, 2.0)) + 0.5), N = floor(G(g + vec2(0.0, 2.0)) + 0.5), O = floor(G(g + vec2(1.0, 2.0)) + 0.5);
    vec3 p0, p1, p2;
    if (eq(A, D) && !eq(B, C)) {
        p0 = (eq(A, E) && eq(B, L)) || (eq(A, C) && eq(A, F) && !eq(B, E) && eq(B, J)) ? A : mix2(A, B);
        p1 = (eq(A, Gg) && eq(C, O)) || (eq(A, B) && eq(A, H) && !eq(Gg, C) && eq(C, M)) ? A : mix2(A, C);
        p2 = A;
    } else if (eq(B, C) && !eq(A, D)) {
        p0 = (eq(B, F) && eq(A, H)) || (eq(B, E) && eq(B, D) && !eq(A, F) && eq(A, I)) ? B : mix2(A, B);
        p1 = (eq(C, H) && eq(A, F)) || (eq(C, Gg) && eq(C, D) && !eq(A, H) && eq(A, I)) ? C : mix2(A, C);
        p2 = B;
    } else if (eq(A, D) && eq(B, C)) {
        if (eq(A, B)) {
            p0 = p1 = p2 = A;
        } else {
            int r = sai_one(A, B, Gg, E) + sai_two(B, A, K, F) + sai_two(B, A, H, N) + sai_one(A, B, L, O);
            p2 = r > 0 ? A : r < 0 ? B : mix4(A, B, C, D);
            p0 = p1 = mix2(A, B);
        }
    } else {
        p2 = mix4(A, B, C, D);
        p0 = (eq(A, C) && eq(A, F) && !eq(B, E) && eq(B, J)) ? A : (eq(B, E) && eq(B, D) && !eq(A, F) && eq(A, I)) ? B : mix2(A, B);
        p1 = (eq(A, B) && eq(A, H) && !eq(Gg, C) && eq(C, M)) ? A : (eq(C, Gg) && eq(C, D) && !eq(A, H) && eq(A, I)) ? C : mix2(A, C);
    }
    return corner.y < 0.5 ? p0 : corner.x < 0.5 ? p1 : p2;
}

void main()
{
    vec2 u = uv;
    if (p1.x > 0.0) {                                   // the curved screen: a barrel, black where it runs off the picture
        vec2 v = u * 2.0 - 1.0;
        u = vec2(v.x * (1.0 + p1.x * v.y * v.y), v.y * (1.0 + p1.x * v.x * v.x)) * 0.5 + 0.5;
        if (u.x < 0.0 || u.y < 0.0 || u.x >= 1.0 || u.y >= 1.0) {
            color = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
    }
    vec2 q = floor(u * vec2(1280.0, 960.0));            // the 1280 x 960 grid's pixel
    vec3 c;
    if (p0.x > 2.5) {
        vec2 g = floor(q * 0.5);
        c = xbr(g, (q - g * 2.0) * 2.0 - 1.0);
    } else if (p0.x > 1.5) {
        vec2 g = floor(q * 0.5);
        c = sai(g, q - g * 2.0);
    } else {                                            // no scaler of ours: the picture itself, as large as it was drawn
        vec2 p = clamp(u * p1.yz, vec2(0.5), p1.yz - 0.5);
        c = texture(tex, p * p2.xy).rgb * 255.0;
    }
    if (p0.y > 0.0 && mod(floor(q.y / p0.z), 2.0) > 0.5)   // scanlines: p0.z lines bright, p0.z dark
        c *= 1.0 - p0.y;
    if (p0.w > 0.0) {                                   // the phosphor mask: red, green and blue stripes
        float off = 1.0 - 0.65 * p0.w, k = mod(q.x, 3.0);
        c *= vec3(k < 0.5 ? 1.0 : off, k > 0.5 && k < 1.5 ? 1.0 : off, k > 1.5 ? 1.0 : off);
    }
    color = vec4(c / 255.0, 1.0);
}
