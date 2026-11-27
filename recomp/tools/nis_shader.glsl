#version 330 core
// NVScaler (NIS_Scaler.h, NVIDIA Image Scaling SDK v1.0.3, MIT) porté en fragment shader : chaque pixel de sortie relit son
// voisinage 6x6 de luminance au lieu de la tuile en mémoire partagée du compute shader d'origine (absent d'OpenGL 3.3).
// Mêmes calculs : carte des contours (GetEdgeMap), filtre normal 6x6, filtres directionnels 0/90/45/135 degrés,
// netteté USM limitée et anti-rebond (CalcLTI), correction appliquée à la couleur bilinéaire. Mode SDR uniquement.
uniform sampler2D u_tex;     // image rendue (filtre linéaire)
uniform sampler2D u_coef;    // 12 x 64 : coefficients du filtre (colonnes 0-5) et de l'USM (colonnes 6-11) par phase
uniform vec2 u_org;          // origine de la zone de sortie (pixels de la cible)
uniform vec2 u_scale;        // kScaleX, kScaleY = entrée / sortie (0,5 à 1)
uniform vec2 u_norm;         // 1 / taille de la texture d'entrée
uniform ivec2 u_imax;        // dernier pixel valide de l'image d'entrée
uniform float u_k[10];       // kDetectRatio, kDetectThres, kMinContrastRatio, kRatioNorm, kSharpStartY, kSharpScaleY,
                             // kSharpStrengthMin, kSharpStrengthScale, kSharpLimitMin, kSharpLimitScale (NVScalerUpdateConfig)
out vec4 o;
#define kEps (1.0 / 255.0)
#define kContrastBoost 1.0
#define kPhaseCount 64

float getY(vec3 c) { return 0.2126 * c.x + 0.7152 * c.y + 0.0722 * c.z; }
float cS(int ph, int i) { return texelFetch(u_coef, ivec2(i, ph), 0).r; }
float cU(int ph, int i) { return texelFetch(u_coef, ivec2(6 + i, ph), 0).r; }

// GetEdgeMap sur le bloc 3x3 dont le coin est (r, c) dans le voisinage 6x6 (p[ligne * 6 + colonne])
vec4 GetEdgeMap(float p[36], int r, int c)
{
#define P(a, b) p[(r + (a)) * 6 + c + (b)]
    float g_0 = abs(P(0, 0) + P(0, 1) + P(0, 2) - P(2, 0) - P(2, 1) - P(2, 2));
    float g_45 = abs(P(1, 0) + P(0, 0) + P(0, 1) - P(2, 1) - P(2, 2) - P(1, 2));
    float g_90 = abs(P(0, 0) + P(1, 0) + P(2, 0) - P(0, 2) - P(1, 2) - P(2, 2));
    float g_135 = abs(P(1, 0) + P(2, 0) + P(2, 1) - P(0, 1) - P(0, 2) - P(1, 2));
#undef P
    float g_0_90_max = max(g_0, g_90);
    float g_0_90_min = min(g_0, g_90);
    float g_45_135_max = max(g_45, g_135);
    float g_45_135_min = min(g_45, g_135);
    if (g_0_90_max + g_45_135_max == 0.0) return vec4(0.0);
    float e_0_90 = min(g_0_90_max / (g_0_90_max + g_45_135_max), 1.0);
    float e_45_135 = 1.0 - e_0_90;
    bool c_0_90 = (g_0_90_max > (g_0_90_min * u_k[0])) && (g_0_90_max > u_k[1]) && (g_0_90_max > g_45_135_min);
    bool c_45_135 = (g_45_135_max > (g_45_135_min * u_k[0])) && (g_45_135_max > u_k[1]) && (g_45_135_max > g_0_90_min);
    bool c_g_0_90 = g_0_90_max == g_0;
    bool c_g_45_135 = g_45_135_max == g_45;
    float f_e_0_90 = (c_0_90 && c_45_135) ? e_0_90 : 1.0;
    float f_e_45_135 = (c_0_90 && c_45_135) ? e_45_135 : 1.0;
    float weight_0 = (c_0_90 && c_g_0_90) ? f_e_0_90 : 0.0;
    float weight_90 = (c_0_90 && !c_g_0_90) ? f_e_0_90 : 0.0;
    float weight_45 = (c_45_135 && c_g_45_135) ? f_e_45_135 : 0.0;
    float weight_135 = (c_45_135 && !c_g_45_135) ? f_e_45_135 : 0.0;
    return vec4(weight_0, weight_90, weight_45, weight_135);
}

float CalcLTI(float p0, float p1, float p2, float p3, float p4, float p5, int phase_index)
{
    bool selector = (phase_index <= kPhaseCount / 2);
    float sel = selector ? p0 : p3;
    float a_min = min(min(p1, p2), sel);
    float a_max = max(max(p1, p2), sel);
    sel = selector ? p2 : p5;
    float b_min = min(min(p3, p4), sel);
    float b_max = max(max(p3, p4), sel);
    float a_cont = a_max - a_min;
    float b_cont = b_max - b_min;
    float cont_ratio = max(a_cont, b_cont) / (min(a_cont, b_cont) + kEps);
    return (1.0 - clamp((cont_ratio - u_k[2]) * u_k[3], 0.0, 1.0)) * kContrastBoost;
}

float EvalPoly6(float pxl[6], int phase_int)
{
    float y = 0.0;
    for (int i = 0; i < 6; ++i) y += cS(phase_int, i) * pxl[i];
    float y_usm = 0.0;
    for (int i = 0; i < 6; ++i) y_usm += cU(phase_int, i) * pxl[i];
    float y_scale = 1.0 - clamp((y - u_k[4]) * u_k[5], 0.0, 1.0);
    float y_sharpness = y_scale * u_k[7] + u_k[6];
    y_usm *= y_sharpness;
    float y_sharpness_limit = (y_scale * u_k[9] + u_k[8]) * y;
    y_usm = min(y_sharpness_limit, max(-y_sharpness_limit, y_usm));
    y_usm *= CalcLTI(pxl[0], pxl[1], pxl[2], pxl[3], pxl[4], pxl[5], phase_int);
    return y + y_usm;
}

float FilterNormal(float p[36], int phase_x_frac_int, int phase_y_frac_int)
{
    float h_acc = 0.0;
    for (int j = 0; j < 6; ++j) {
        float v_acc = 0.0;
        for (int i = 0; i < 6; ++i) v_acc += p[i * 6 + j] * cS(phase_y_frac_int, i);
        h_acc += v_acc * cS(phase_x_frac_int, j);
    }
    return h_acc;
}

float AddDirFilters(float p[36], float phase_x_frac, float phase_y_frac, int phase_x_frac_int, int phase_y_frac_int, vec4 w)
{
#define Q(a, b) p[(a) * 6 + (b)]
    float f = 0.0;
    float t[6];
    if (w.x > 0.0) {   // 0 degré
        for (int i = 0; i < 6; ++i) t[i] = mix(Q(i, 2), Q(i, 3), phase_x_frac);
        f += EvalPoly6(t, phase_y_frac_int) * w.x;
    }
    if (w.y > 0.0) {   // 90 degrés
        for (int i = 0; i < 6; ++i) t[i] = mix(Q(2, i), Q(3, i), phase_y_frac);
        f += EvalPoly6(t, phase_x_frac_int) * w.y;
    }
    if (w.z > 0.0) {   // 45 degrés
        float pb = 0.5 + 0.5 * (phase_x_frac - phase_y_frac);
        float tt[7];
        tt[1] = mix(Q(2, 1), Q(1, 2), pb);
        tt[3] = mix(Q(3, 2), Q(2, 3), pb);
        tt[5] = mix(Q(4, 3), Q(3, 4), pb);
        pb = pb - 0.5;
        float a = (pb >= 0.0) ? Q(0, 2) : Q(2, 0);
        float b = (pb >= 0.0) ? Q(1, 3) : Q(3, 1);
        float c = (pb >= 0.0) ? Q(2, 4) : Q(4, 2);
        float d = (pb >= 0.0) ? Q(3, 5) : Q(5, 3);
        tt[0] = mix(Q(1, 1), a, abs(pb));
        tt[2] = mix(Q(2, 2), b, abs(pb));
        tt[4] = mix(Q(3, 3), c, abs(pb));
        tt[6] = mix(Q(4, 4), d, abs(pb));
        float pp = phase_x_frac + phase_y_frac;
        if (pp >= 1.0) { for (int i = 0; i < 6; i++) t[i] = tt[i + 1]; pp = pp - 1.0; }
        else { for (int i = 0; i < 6; i++) t[i] = tt[i]; }
        f += EvalPoly6(t, int(pp * 64.0)) * w.z;
    }
    if (w.w > 0.0) {   // 135 degrés
        float pb = 0.5 * (phase_x_frac + phase_y_frac);
        float tt[7];
        tt[1] = mix(Q(3, 1), Q(4, 2), pb);
        tt[3] = mix(Q(2, 2), Q(3, 3), pb);
        tt[5] = mix(Q(1, 3), Q(2, 4), pb);
        pb = pb - 0.5;
        float a = (pb >= 0.0) ? Q(5, 2) : Q(3, 0);
        float b = (pb >= 0.0) ? Q(4, 3) : Q(2, 1);
        float c = (pb >= 0.0) ? Q(3, 4) : Q(1, 2);
        float d = (pb >= 0.0) ? Q(2, 5) : Q(0, 3);
        tt[0] = mix(Q(4, 1), a, abs(pb));
        tt[2] = mix(Q(3, 2), b, abs(pb));
        tt[4] = mix(Q(2, 3), c, abs(pb));
        tt[6] = mix(Q(1, 4), d, abs(pb));
        float pp = 1.0 + (phase_x_frac - phase_y_frac);
        if (pp >= 1.0) { for (int i = 0; i < 6; ++i) t[i] = tt[i + 1]; pp = pp - 1.0; }
        else { for (int i = 0; i < 6; ++i) t[i] = tt[i]; }
        f += EvalPoly6(t, int(pp * 64.0)) * w.w;
    }
#undef Q
    return f;
}

void main()
{
    vec2 dst = floor(gl_FragCoord.xy - u_org);
    vec2 src = (0.5 + dst) * u_scale - 0.5;
    vec2 fl = floor(src);
    ivec2 ip = ivec2(fl);
    vec2 fr = src - fl;
    int fx_int = int(fr.x * float(kPhaseCount)), fy_int = int(fr.y * float(kPhaseCount));
    float p[36];   // voisinage 6x6 de luminance, coin = (ip - 2), comme la tuile de NVScaler
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 6; ++j)
            p[i * 6 + j] = getY(texelFetch(u_tex, clamp(ip + ivec2(j - 2, i - 2), ivec2(0), u_imax), 0).rgb);
    // cartes de contours des 4 pixels source entourant le point (centres ip + (j, i))
    vec4 e00 = GetEdgeMap(p, 1, 1), e01 = GetEdgeMap(p, 1, 2), e10 = GetEdgeMap(p, 2, 1), e11 = GetEdgeMap(p, 2, 2);
    vec4 w = mix(mix(e00, e01, fr.x), mix(e10, e11, fr.x), fr.y);
    float baseWeight = 1.0 - w.x - w.y - w.z - w.w;
    float opY = FilterNormal(p, fx_int, fy_int) * baseWeight;
    opY += AddDirFilters(p, fr.x, fr.y, fx_int, fy_int, w);
    vec2 coord = min(src + 0.5, vec2(u_imax) + 0.5) * u_norm;   // couleur bilinéaire, corrigée par la luminance filtrée
    vec4 op = textureLod(u_tex, coord, 0.0);
    float corr = opY - getY(op.rgb);
    o = vec4(op.rgb + corr, 1.0);
}
