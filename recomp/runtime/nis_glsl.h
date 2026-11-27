/* NVIDIA Image Scaling (NIS) v1.0.3, porté en fragment shader GLSL 3.30 pour le moteur de rendu du portage.
 * Source : NVIDIAGameWorks/NVIDIAImageScaling (NIS/NIS_Scaler.h, NIS/NIS_Config.h), licence MIT ci-dessous, conservée.
 * Fichier généré par recomp/tools/gen_nis.py : ne pas modifier à la main. */
/*
 * The MIT License(MIT)
 * 
 * Copyright(c) 2022 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * 
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files(the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and / or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions :
 * 
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 * 
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
#pragma once
static const float NIS_COEF_SCALE[64][6] = {
    { 0.0f, 0.0f, 1.0000f, 0.0f, 0.0f, 0.0f },
    { 0.0029f, -0.0127f, 1.0000f, 0.0132f, -0.0034f, 0.0f },
    { 0.0063f, -0.0249f, 0.9985f, 0.0269f, -0.0068f, 0.0f },
    { 0.0088f, -0.0361f, 0.9956f, 0.0415f, -0.0103f, 0.0005f },
    { 0.0117f, -0.0474f, 0.9932f, 0.0562f, -0.0142f, 0.0005f },
    { 0.0142f, -0.0576f, 0.9897f, 0.0713f, -0.0181f, 0.0005f },
    { 0.0166f, -0.0674f, 0.9844f, 0.0874f, -0.0220f, 0.0010f },
    { 0.0186f, -0.0762f, 0.9785f, 0.1040f, -0.0264f, 0.0015f },
    { 0.0205f, -0.0850f, 0.9727f, 0.1206f, -0.0308f, 0.0020f },
    { 0.0225f, -0.0928f, 0.9648f, 0.1382f, -0.0352f, 0.0024f },
    { 0.0239f, -0.1006f, 0.9575f, 0.1558f, -0.0396f, 0.0029f },
    { 0.0254f, -0.1074f, 0.9487f, 0.1738f, -0.0439f, 0.0034f },
    { 0.0264f, -0.1138f, 0.9390f, 0.1929f, -0.0488f, 0.0044f },
    { 0.0278f, -0.1191f, 0.9282f, 0.2119f, -0.0537f, 0.0049f },
    { 0.0288f, -0.1245f, 0.9170f, 0.2310f, -0.0581f, 0.0059f },
    { 0.0293f, -0.1294f, 0.9058f, 0.2510f, -0.0630f, 0.0063f },
    { 0.0303f, -0.1333f, 0.8926f, 0.2710f, -0.0679f, 0.0073f },
    { 0.0308f, -0.1367f, 0.8789f, 0.2915f, -0.0728f, 0.0083f },
    { 0.0308f, -0.1401f, 0.8657f, 0.3120f, -0.0776f, 0.0093f },
    { 0.0313f, -0.1426f, 0.8506f, 0.3330f, -0.0825f, 0.0103f },
    { 0.0313f, -0.1445f, 0.8354f, 0.3540f, -0.0874f, 0.0112f },
    { 0.0313f, -0.1460f, 0.8193f, 0.3755f, -0.0923f, 0.0122f },
    { 0.0313f, -0.1470f, 0.8022f, 0.3965f, -0.0967f, 0.0137f },
    { 0.0308f, -0.1479f, 0.7856f, 0.4185f, -0.1016f, 0.0146f },
    { 0.0303f, -0.1479f, 0.7681f, 0.4399f, -0.1060f, 0.0156f },
    { 0.0298f, -0.1479f, 0.7505f, 0.4614f, -0.1104f, 0.0166f },
    { 0.0293f, -0.1470f, 0.7314f, 0.4829f, -0.1147f, 0.0181f },
    { 0.0288f, -0.1460f, 0.7119f, 0.5049f, -0.1187f, 0.0190f },
    { 0.0278f, -0.1445f, 0.6929f, 0.5264f, -0.1226f, 0.0200f },
    { 0.0273f, -0.1431f, 0.6724f, 0.5479f, -0.1260f, 0.0215f },
    { 0.0264f, -0.1411f, 0.6528f, 0.5693f, -0.1299f, 0.0225f },
    { 0.0254f, -0.1387f, 0.6323f, 0.5903f, -0.1328f, 0.0234f },
    { 0.0244f, -0.1357f, 0.6113f, 0.6113f, -0.1357f, 0.0244f },
    { 0.0234f, -0.1328f, 0.5903f, 0.6323f, -0.1387f, 0.0254f },
    { 0.0225f, -0.1299f, 0.5693f, 0.6528f, -0.1411f, 0.0264f },
    { 0.0215f, -0.1260f, 0.5479f, 0.6724f, -0.1431f, 0.0273f },
    { 0.0200f, -0.1226f, 0.5264f, 0.6929f, -0.1445f, 0.0278f },
    { 0.0190f, -0.1187f, 0.5049f, 0.7119f, -0.1460f, 0.0288f },
    { 0.0181f, -0.1147f, 0.4829f, 0.7314f, -0.1470f, 0.0293f },
    { 0.0166f, -0.1104f, 0.4614f, 0.7505f, -0.1479f, 0.0298f },
    { 0.0156f, -0.1060f, 0.4399f, 0.7681f, -0.1479f, 0.0303f },
    { 0.0146f, -0.1016f, 0.4185f, 0.7856f, -0.1479f, 0.0308f },
    { 0.0137f, -0.0967f, 0.3965f, 0.8022f, -0.1470f, 0.0313f },
    { 0.0122f, -0.0923f, 0.3755f, 0.8193f, -0.1460f, 0.0313f },
    { 0.0112f, -0.0874f, 0.3540f, 0.8354f, -0.1445f, 0.0313f },
    { 0.0103f, -0.0825f, 0.3330f, 0.8506f, -0.1426f, 0.0313f },
    { 0.0093f, -0.0776f, 0.3120f, 0.8657f, -0.1401f, 0.0308f },
    { 0.0083f, -0.0728f, 0.2915f, 0.8789f, -0.1367f, 0.0308f },
    { 0.0073f, -0.0679f, 0.2710f, 0.8926f, -0.1333f, 0.0303f },
    { 0.0063f, -0.0630f, 0.2510f, 0.9058f, -0.1294f, 0.0293f },
    { 0.0059f, -0.0581f, 0.2310f, 0.9170f, -0.1245f, 0.0288f },
    { 0.0049f, -0.0537f, 0.2119f, 0.9282f, -0.1191f, 0.0278f },
    { 0.0044f, -0.0488f, 0.1929f, 0.9390f, -0.1138f, 0.0264f },
    { 0.0034f, -0.0439f, 0.1738f, 0.9487f, -0.1074f, 0.0254f },
    { 0.0029f, -0.0396f, 0.1558f, 0.9575f, -0.1006f, 0.0239f },
    { 0.0024f, -0.0352f, 0.1382f, 0.9648f, -0.0928f, 0.0225f },
    { 0.0020f, -0.0308f, 0.1206f, 0.9727f, -0.0850f, 0.0205f },
    { 0.0015f, -0.0264f, 0.1040f, 0.9785f, -0.0762f, 0.0186f },
    { 0.0010f, -0.0220f, 0.0874f, 0.9844f, -0.0674f, 0.0166f },
    { 0.0005f, -0.0181f, 0.0713f, 0.9897f, -0.0576f, 0.0142f },
    { 0.0005f, -0.0142f, 0.0562f, 0.9932f, -0.0474f, 0.0117f },
    { 0.0005f, -0.0103f, 0.0415f, 0.9956f, -0.0361f, 0.0088f },
    { 0.0f, -0.0068f, 0.0269f, 0.9985f, -0.0249f, 0.0063f },
    { 0.0f, -0.0034f, 0.0132f, 1.0000f, -0.0127f, 0.0029f },
};
static const float NIS_COEF_USM[64][6] = {
    { 0.0f, -0.6001f, 1.2002f, -0.6001f, 0.0f, 0.0f },
    { 0.0029f, -0.6084f, 1.1987f, -0.5903f, -0.0029f, 0.0f },
    { 0.0049f, -0.6147f, 1.1958f, -0.5791f, -0.0068f, 0.0005f },
    { 0.0073f, -0.6196f, 1.1890f, -0.5659f, -0.0103f, 0.0f },
    { 0.0093f, -0.6235f, 1.1802f, -0.5513f, -0.0151f, 0.0f },
    { 0.0112f, -0.6265f, 1.1699f, -0.5352f, -0.0195f, 0.0005f },
    { 0.0122f, -0.6270f, 1.1582f, -0.5181f, -0.0259f, 0.0005f },
    { 0.0142f, -0.6284f, 1.1455f, -0.5005f, -0.0317f, 0.0005f },
    { 0.0156f, -0.6265f, 1.1274f, -0.4790f, -0.0386f, 0.0005f },
    { 0.0166f, -0.6235f, 1.1089f, -0.4570f, -0.0454f, 0.0010f },
    { 0.0176f, -0.6187f, 1.0879f, -0.4346f, -0.0532f, 0.0010f },
    { 0.0181f, -0.6138f, 1.0659f, -0.4102f, -0.0615f, 0.0015f },
    { 0.0190f, -0.6069f, 1.0405f, -0.3843f, -0.0698f, 0.0015f },
    { 0.0195f, -0.6006f, 1.0161f, -0.3574f, -0.0796f, 0.0020f },
    { 0.0200f, -0.5928f, 0.9893f, -0.3286f, -0.0898f, 0.0024f },
    { 0.0200f, -0.5820f, 0.9580f, -0.2988f, -0.1001f, 0.0029f },
    { 0.0200f, -0.5728f, 0.9292f, -0.2690f, -0.1104f, 0.0034f },
    { 0.0200f, -0.5620f, 0.8975f, -0.2368f, -0.1226f, 0.0039f },
    { 0.0205f, -0.5498f, 0.8643f, -0.2046f, -0.1343f, 0.0044f },
    { 0.0200f, -0.5371f, 0.8301f, -0.1709f, -0.1465f, 0.0049f },
    { 0.0195f, -0.5239f, 0.7944f, -0.1367f, -0.1587f, 0.0054f },
    { 0.0195f, -0.5107f, 0.7598f, -0.1021f, -0.1724f, 0.0059f },
    { 0.0190f, -0.4966f, 0.7231f, -0.0649f, -0.1865f, 0.0063f },
    { 0.0186f, -0.4819f, 0.6846f, -0.0288f, -0.1997f, 0.0068f },
    { 0.0186f, -0.4668f, 0.6460f, 0.0093f, -0.2144f, 0.0073f },
    { 0.0176f, -0.4507f, 0.6055f, 0.0479f, -0.2290f, 0.0083f },
    { 0.0171f, -0.4370f, 0.5693f, 0.0859f, -0.2446f, 0.0088f },
    { 0.0161f, -0.4199f, 0.5283f, 0.1255f, -0.2598f, 0.0098f },
    { 0.0161f, -0.4048f, 0.4883f, 0.1655f, -0.2754f, 0.0103f },
    { 0.0151f, -0.3887f, 0.4497f, 0.2041f, -0.2910f, 0.0107f },
    { 0.0142f, -0.3711f, 0.4072f, 0.2446f, -0.3066f, 0.0117f },
    { 0.0137f, -0.3555f, 0.3672f, 0.2852f, -0.3228f, 0.0122f },
    { 0.0132f, -0.3394f, 0.3262f, 0.3262f, -0.3394f, 0.0132f },
    { 0.0122f, -0.3228f, 0.2852f, 0.3672f, -0.3555f, 0.0137f },
    { 0.0117f, -0.3066f, 0.2446f, 0.4072f, -0.3711f, 0.0142f },
    { 0.0107f, -0.2910f, 0.2041f, 0.4497f, -0.3887f, 0.0151f },
    { 0.0103f, -0.2754f, 0.1655f, 0.4883f, -0.4048f, 0.0161f },
    { 0.0098f, -0.2598f, 0.1255f, 0.5283f, -0.4199f, 0.0161f },
    { 0.0088f, -0.2446f, 0.0859f, 0.5693f, -0.4370f, 0.0171f },
    { 0.0083f, -0.2290f, 0.0479f, 0.6055f, -0.4507f, 0.0176f },
    { 0.0073f, -0.2144f, 0.0093f, 0.6460f, -0.4668f, 0.0186f },
    { 0.0068f, -0.1997f, -0.0288f, 0.6846f, -0.4819f, 0.0186f },
    { 0.0063f, -0.1865f, -0.0649f, 0.7231f, -0.4966f, 0.0190f },
    { 0.0059f, -0.1724f, -0.1021f, 0.7598f, -0.5107f, 0.0195f },
    { 0.0054f, -0.1587f, -0.1367f, 0.7944f, -0.5239f, 0.0195f },
    { 0.0049f, -0.1465f, -0.1709f, 0.8301f, -0.5371f, 0.0200f },
    { 0.0044f, -0.1343f, -0.2046f, 0.8643f, -0.5498f, 0.0205f },
    { 0.0039f, -0.1226f, -0.2368f, 0.8975f, -0.5620f, 0.0200f },
    { 0.0034f, -0.1104f, -0.2690f, 0.9292f, -0.5728f, 0.0200f },
    { 0.0029f, -0.1001f, -0.2988f, 0.9580f, -0.5820f, 0.0200f },
    { 0.0024f, -0.0898f, -0.3286f, 0.9893f, -0.5928f, 0.0200f },
    { 0.0020f, -0.0796f, -0.3574f, 1.0161f, -0.6006f, 0.0195f },
    { 0.0015f, -0.0698f, -0.3843f, 1.0405f, -0.6069f, 0.0190f },
    { 0.0015f, -0.0615f, -0.4102f, 1.0659f, -0.6138f, 0.0181f },
    { 0.0010f, -0.0532f, -0.4346f, 1.0879f, -0.6187f, 0.0176f },
    { 0.0010f, -0.0454f, -0.4570f, 1.1089f, -0.6235f, 0.0166f },
    { 0.0005f, -0.0386f, -0.4790f, 1.1274f, -0.6265f, 0.0156f },
    { 0.0005f, -0.0317f, -0.5005f, 1.1455f, -0.6284f, 0.0142f },
    { 0.0005f, -0.0259f, -0.5181f, 1.1582f, -0.6270f, 0.0122f },
    { 0.0005f, -0.0195f, -0.5352f, 1.1699f, -0.6265f, 0.0112f },
    { 0.0f, -0.0151f, -0.5513f, 1.1802f, -0.6235f, 0.0093f },
    { 0.0f, -0.0103f, -0.5659f, 1.1890f, -0.6196f, 0.0073f },
    { 0.0005f, -0.0068f, -0.5791f, 1.1958f, -0.6147f, 0.0049f },
    { 0.0f, -0.0029f, -0.5903f, 1.1987f, -0.6084f, 0.0029f },
};
static const char* NIS_SCALER_FS =
"#version 330 core\n"
"// NVScaler (NIS_Scaler.h, NVIDIA Image Scaling SDK v1.0.3, MIT) porté en fragment shader : chaque pixel de sortie relit son\n"
"// voisinage 6x6 de luminance au lieu de la tuile en mémoire partagée du compute shader d'origine (absent d'OpenGL 3.3).\n"
"// Mêmes calculs : carte des contours (GetEdgeMap), filtre normal 6x6, filtres directionnels 0/90/45/135 degrés,\n"
"// netteté USM limitée et anti-rebond (CalcLTI), correction appliquée à la couleur bilinéaire. Mode SDR uniquement.\n"
"uniform sampler2D u_tex;     // image rendue (filtre linéaire)\n"
"uniform sampler2D u_coef;    // 12 x 64 : coefficients du filtre (colonnes 0-5) et de l'USM (colonnes 6-11) par phase\n"
"uniform vec2 u_org;          // origine de la zone de sortie (pixels de la cible)\n"
"uniform vec2 u_scale;        // kScaleX, kScaleY = entrée / sortie (0,5 à 1)\n"
"uniform vec2 u_norm;         // 1 / taille de la texture d'entrée\n"
"uniform ivec2 u_imax;        // dernier pixel valide de l'image d'entrée\n"
"uniform float u_k[10];       // kDetectRatio, kDetectThres, kMinContrastRatio, kRatioNorm, kSharpStartY, kSharpScaleY,\n"
"                             // kSharpStrengthMin, kSharpStrengthScale, kSharpLimitMin, kSharpLimitScale (NVScalerUpdateConfig)\n"
"out vec4 o;\n"
"#define kEps (1.0 / 255.0)\n"
"#define kContrastBoost 1.0\n"
"#define kPhaseCount 64\n"
"\n"
"float getY(vec3 c) { return 0.2126 * c.x + 0.7152 * c.y + 0.0722 * c.z; }\n"
"float cS(int ph, int i) { return texelFetch(u_coef, ivec2(i, ph), 0).r; }\n"
"float cU(int ph, int i) { return texelFetch(u_coef, ivec2(6 + i, ph), 0).r; }\n"
"\n"
"// GetEdgeMap sur le bloc 3x3 dont le coin est (r, c) dans le voisinage 6x6 (p[ligne * 6 + colonne])\n"
"vec4 GetEdgeMap(float p[36], int r, int c)\n"
"{\n"
"#define P(a, b) p[(r + (a)) * 6 + c + (b)]\n"
"    float g_0 = abs(P(0, 0) + P(0, 1) + P(0, 2) - P(2, 0) - P(2, 1) - P(2, 2));\n"
"    float g_45 = abs(P(1, 0) + P(0, 0) + P(0, 1) - P(2, 1) - P(2, 2) - P(1, 2));\n"
"    float g_90 = abs(P(0, 0) + P(1, 0) + P(2, 0) - P(0, 2) - P(1, 2) - P(2, 2));\n"
"    float g_135 = abs(P(1, 0) + P(2, 0) + P(2, 1) - P(0, 1) - P(0, 2) - P(1, 2));\n"
"#undef P\n"
"    float g_0_90_max = max(g_0, g_90);\n"
"    float g_0_90_min = min(g_0, g_90);\n"
"    float g_45_135_max = max(g_45, g_135);\n"
"    float g_45_135_min = min(g_45, g_135);\n"
"    if (g_0_90_max + g_45_135_max == 0.0) return vec4(0.0);\n"
"    float e_0_90 = min(g_0_90_max / (g_0_90_max + g_45_135_max), 1.0);\n"
"    float e_45_135 = 1.0 - e_0_90;\n"
"    bool c_0_90 = (g_0_90_max > (g_0_90_min * u_k[0])) && (g_0_90_max > u_k[1]) && (g_0_90_max > g_45_135_min);\n"
"    bool c_45_135 = (g_45_135_max > (g_45_135_min * u_k[0])) && (g_45_135_max > u_k[1]) && (g_45_135_max > g_0_90_min);\n"
"    bool c_g_0_90 = g_0_90_max == g_0;\n"
"    bool c_g_45_135 = g_45_135_max == g_45;\n"
"    float f_e_0_90 = (c_0_90 && c_45_135) ? e_0_90 : 1.0;\n"
"    float f_e_45_135 = (c_0_90 && c_45_135) ? e_45_135 : 1.0;\n"
"    float weight_0 = (c_0_90 && c_g_0_90) ? f_e_0_90 : 0.0;\n"
"    float weight_90 = (c_0_90 && !c_g_0_90) ? f_e_0_90 : 0.0;\n"
"    float weight_45 = (c_45_135 && c_g_45_135) ? f_e_45_135 : 0.0;\n"
"    float weight_135 = (c_45_135 && !c_g_45_135) ? f_e_45_135 : 0.0;\n"
"    return vec4(weight_0, weight_90, weight_45, weight_135);\n"
"}\n"
"\n"
"float CalcLTI(float p0, float p1, float p2, float p3, float p4, float p5, int phase_index)\n"
"{\n"
"    bool selector = (phase_index <= kPhaseCount / 2);\n"
"    float sel = selector ? p0 : p3;\n"
"    float a_min = min(min(p1, p2), sel);\n"
"    float a_max = max(max(p1, p2), sel);\n"
"    sel = selector ? p2 : p5;\n"
"    float b_min = min(min(p3, p4), sel);\n"
"    float b_max = max(max(p3, p4), sel);\n"
"    float a_cont = a_max - a_min;\n"
"    float b_cont = b_max - b_min;\n"
"    float cont_ratio = max(a_cont, b_cont) / (min(a_cont, b_cont) + kEps);\n"
"    return (1.0 - clamp((cont_ratio - u_k[2]) * u_k[3], 0.0, 1.0)) * kContrastBoost;\n"
"}\n"
"\n"
"float EvalPoly6(float pxl[6], int phase_int)\n"
"{\n"
"    float y = 0.0;\n"
"    for (int i = 0; i < 6; ++i) y += cS(phase_int, i) * pxl[i];\n"
"    float y_usm = 0.0;\n"
"    for (int i = 0; i < 6; ++i) y_usm += cU(phase_int, i) * pxl[i];\n"
"    float y_scale = 1.0 - clamp((y - u_k[4]) * u_k[5], 0.0, 1.0);\n"
"    float y_sharpness = y_scale * u_k[7] + u_k[6];\n"
"    y_usm *= y_sharpness;\n"
"    float y_sharpness_limit = (y_scale * u_k[9] + u_k[8]) * y;\n"
"    y_usm = min(y_sharpness_limit, max(-y_sharpness_limit, y_usm));\n"
"    y_usm *= CalcLTI(pxl[0], pxl[1], pxl[2], pxl[3], pxl[4], pxl[5], phase_int);\n"
"    return y + y_usm;\n"
"}\n"
"\n"
"float FilterNormal(float p[36], int phase_x_frac_int, int phase_y_frac_int)\n"
"{\n"
"    float h_acc = 0.0;\n"
"    for (int j = 0; j < 6; ++j) {\n"
"        float v_acc = 0.0;\n"
"        for (int i = 0; i < 6; ++i) v_acc += p[i * 6 + j] * cS(phase_y_frac_int, i);\n"
"        h_acc += v_acc * cS(phase_x_frac_int, j);\n"
"    }\n"
"    return h_acc;\n"
"}\n"
"\n"
"float AddDirFilters(float p[36], float phase_x_frac, float phase_y_frac, int phase_x_frac_int, int phase_y_frac_int, vec4 w)\n"
"{\n"
"#define Q(a, b) p[(a) * 6 + (b)]\n"
"    float f = 0.0;\n"
"    float t[6];\n"
"    if (w.x > 0.0) {   // 0 degré\n"
"        for (int i = 0; i < 6; ++i) t[i] = mix(Q(i, 2), Q(i, 3), phase_x_frac);\n"
"        f += EvalPoly6(t, phase_y_frac_int) * w.x;\n"
"    }\n"
"    if (w.y > 0.0) {   // 90 degrés\n"
"        for (int i = 0; i < 6; ++i) t[i] = mix(Q(2, i), Q(3, i), phase_y_frac);\n"
"        f += EvalPoly6(t, phase_x_frac_int) * w.y;\n"
"    }\n"
"    if (w.z > 0.0) {   // 45 degrés\n"
"        float pb = 0.5 + 0.5 * (phase_x_frac - phase_y_frac);\n"
"        float tt[7];\n"
"        tt[1] = mix(Q(2, 1), Q(1, 2), pb);\n"
"        tt[3] = mix(Q(3, 2), Q(2, 3), pb);\n"
"        tt[5] = mix(Q(4, 3), Q(3, 4), pb);\n"
"        pb = pb - 0.5;\n"
"        float a = (pb >= 0.0) ? Q(0, 2) : Q(2, 0);\n"
"        float b = (pb >= 0.0) ? Q(1, 3) : Q(3, 1);\n"
"        float c = (pb >= 0.0) ? Q(2, 4) : Q(4, 2);\n"
"        float d = (pb >= 0.0) ? Q(3, 5) : Q(5, 3);\n"
"        tt[0] = mix(Q(1, 1), a, abs(pb));\n"
"        tt[2] = mix(Q(2, 2), b, abs(pb));\n"
"        tt[4] = mix(Q(3, 3), c, abs(pb));\n"
"        tt[6] = mix(Q(4, 4), d, abs(pb));\n"
"        float pp = phase_x_frac + phase_y_frac;\n"
"        if (pp >= 1.0) { for (int i = 0; i < 6; i++) t[i] = tt[i + 1]; pp = pp - 1.0; }\n"
"        else { for (int i = 0; i < 6; i++) t[i] = tt[i]; }\n"
"        f += EvalPoly6(t, int(pp * 64.0)) * w.z;\n"
"    }\n"
"    if (w.w > 0.0) {   // 135 degrés\n"
"        float pb = 0.5 * (phase_x_frac + phase_y_frac);\n"
"        float tt[7];\n"
"        tt[1] = mix(Q(3, 1), Q(4, 2), pb);\n"
"        tt[3] = mix(Q(2, 2), Q(3, 3), pb);\n"
"        tt[5] = mix(Q(1, 3), Q(2, 4), pb);\n"
"        pb = pb - 0.5;\n"
"        float a = (pb >= 0.0) ? Q(5, 2) : Q(3, 0);\n"
"        float b = (pb >= 0.0) ? Q(4, 3) : Q(2, 1);\n"
"        float c = (pb >= 0.0) ? Q(3, 4) : Q(1, 2);\n"
"        float d = (pb >= 0.0) ? Q(2, 5) : Q(0, 3);\n"
"        tt[0] = mix(Q(4, 1), a, abs(pb));\n"
"        tt[2] = mix(Q(3, 2), b, abs(pb));\n"
"        tt[4] = mix(Q(2, 3), c, abs(pb));\n"
"        tt[6] = mix(Q(1, 4), d, abs(pb));\n"
"        float pp = 1.0 + (phase_x_frac - phase_y_frac);\n"
"        if (pp >= 1.0) { for (int i = 0; i < 6; ++i) t[i] = tt[i + 1]; pp = pp - 1.0; }\n"
"        else { for (int i = 0; i < 6; ++i) t[i] = tt[i]; }\n"
"        f += EvalPoly6(t, int(pp * 64.0)) * w.w;\n"
"    }\n"
"#undef Q\n"
"    return f;\n"
"}\n"
"\n"
"void main()\n"
"{\n"
"    vec2 dst = floor(gl_FragCoord.xy - u_org);\n"
"    vec2 src = (0.5 + dst) * u_scale - 0.5;\n"
"    vec2 fl = floor(src);\n"
"    ivec2 ip = ivec2(fl);\n"
"    vec2 fr = src - fl;\n"
"    int fx_int = int(fr.x * float(kPhaseCount)), fy_int = int(fr.y * float(kPhaseCount));\n"
"    float p[36];   // voisinage 6x6 de luminance, coin = (ip - 2), comme la tuile de NVScaler\n"
"    for (int i = 0; i < 6; ++i)\n"
"        for (int j = 0; j < 6; ++j)\n"
"            p[i * 6 + j] = getY(texelFetch(u_tex, clamp(ip + ivec2(j - 2, i - 2), ivec2(0), u_imax), 0).rgb);\n"
"    // cartes de contours des 4 pixels source entourant le point (centres ip + (j, i))\n"
"    vec4 e00 = GetEdgeMap(p, 1, 1), e01 = GetEdgeMap(p, 1, 2), e10 = GetEdgeMap(p, 2, 1), e11 = GetEdgeMap(p, 2, 2);\n"
"    vec4 w = mix(mix(e00, e01, fr.x), mix(e10, e11, fr.x), fr.y);\n"
"    float baseWeight = 1.0 - w.x - w.y - w.z - w.w;\n"
"    float opY = FilterNormal(p, fx_int, fy_int) * baseWeight;\n"
"    opY += AddDirFilters(p, fr.x, fr.y, fx_int, fy_int, w);\n"
"    vec2 coord = min(src + 0.5, vec2(u_imax) + 0.5) * u_norm;   // couleur bilinéaire, corrigée par la luminance filtrée\n"
"    vec4 op = textureLod(u_tex, coord, 0.0);\n"
"    float corr = opY - getY(op.rgb);\n"
"    o = vec4(op.rgb + corr, 1.0);\n"
"}\n"
;
