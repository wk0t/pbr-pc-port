/* AMD FidelityFX Super Resolution 1 (FSR 1) : EASU (agrandissement) et RCAS (netteté), portage GLSL 3.30 de la version 32 bits de
 * ffx_fsr1.h v1.20210629 (https://github.com/GPUOpen-Effects/FidelityFX-FSR).
 *
 * Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files
 * (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions: The above copyright notice and this permission notice shall be included in all copies or
 * substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
 * NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * Adaptations : textureGather (GL 4.0) remplacé par quatre texelFetch dans le même ordre (x = (i0,j1), y = (i1,j1), z = (i1,j0),
 * w = (i0,j0)) ; approximations de ffx_a.h (APrxLoRcpF1, APrxLoRsqF1) reproduites par manipulation de bits. */
#ifndef FSR1_GLSL_H
#define FSR1_GLSL_H

static const char* FSR1_EASU_FS =
"#version 330 core\n"
"out vec4 o_color;\n"
"uniform sampler2D u_tex;\n"
"uniform vec4 u_con0, u_con1, u_con2, u_con3;\n"
"uniform vec2 u_org;\n"   /* origine de la zone de sortie (pixels de la fenêtre) */
"float rcpLo(float a){ return uintBitsToFloat(uint(0x7ef07ebb) - floatBitsToUint(a)); }\n"
"float rsqLo(float a){ return uintBitsToFloat(uint(0x5f347d74) - (floatBitsToUint(a) >> 1)); }\n"
"vec4 gath(vec2 p, int ch){\n"
"  ivec2 sz = textureSize(u_tex, 0); vec2 t = p * vec2(sz) - 0.5; ivec2 i = ivec2(floor(t));\n"
"  ivec2 mx = sz - 1;\n"
"  vec4 a = texelFetch(u_tex, clamp(i + ivec2(0, 1), ivec2(0), mx), 0), b = texelFetch(u_tex, clamp(i + ivec2(1, 1), ivec2(0), mx), 0);\n"
"  vec4 c = texelFetch(u_tex, clamp(i + ivec2(1, 0), ivec2(0), mx), 0), d = texelFetch(u_tex, clamp(i, ivec2(0), mx), 0);\n"
"  return vec4(a[ch], b[ch], c[ch], d[ch]);\n"
"}\n"
"void tapF(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c){\n"
"  vec2 v; v.x = (off.x * ( dir.x)) + (off.y * dir.y); v.y = (off.x * (-dir.y)) + (off.y * dir.x);\n"
"  v *= len; float d2 = v.x * v.x + v.y * v.y; d2 = min(d2, clp);\n"
"  float wB = (2.0 / 5.0) * d2 + (-1.0); float wA = lob * d2 + (-1.0); wB *= wB; wA *= wA;\n"
"  wB = (25.0 / 16.0) * wB + (-(25.0 / 16.0 - 1.0)); float w = wB * wA; aC += c * w; aW += w;\n"
"}\n"
"void setF(inout vec2 dir, inout float len, vec2 pp, bool biS, bool biT, bool biU, bool biV, float lA, float lB, float lC, float lD, float lE){\n"
"  float w = 0.0;\n"
"  if(biS) w = (1.0 - pp.x) * (1.0 - pp.y); if(biT) w = pp.x * (1.0 - pp.y); if(biU) w = (1.0 - pp.x) * pp.y; if(biV) w = pp.x * pp.y;\n"
"  float dc = lD - lC; float cb = lC - lB; float lenX = max(abs(dc), abs(cb)); lenX = rcpLo(lenX);\n"
"  float dirX = lD - lB; dir.x += dirX * w; lenX = clamp(abs(dirX) * lenX, 0.0, 1.0); lenX *= lenX; len += lenX * w;\n"
"  float ec = lE - lC; float ca = lC - lA; float lenY = max(abs(ec), abs(ca)); lenY = rcpLo(lenY);\n"
"  float dirY = lE - lA; dir.y += dirY * w; lenY = clamp(abs(dirY) * lenY, 0.0, 1.0); lenY *= lenY; len += lenY * w;\n"
"}\n"
"void main(){\n"
"  vec2 ip = floor(gl_FragCoord.xy - u_org);\n"
"  vec2 pp = ip * u_con0.xy + u_con0.zw; vec2 fp = floor(pp); pp -= fp;\n"
"  vec2 p0 = fp * u_con1.xy + u_con1.zw; vec2 p1 = p0 + u_con2.xy; vec2 p2 = p0 + u_con2.zw; vec2 p3 = p0 + u_con3.xy;\n"
"  vec4 bczzR = gath(p0, 0), bczzG = gath(p0, 1), bczzB = gath(p0, 2);\n"
"  vec4 ijfeR = gath(p1, 0), ijfeG = gath(p1, 1), ijfeB = gath(p1, 2);\n"
"  vec4 klhgR = gath(p2, 0), klhgG = gath(p2, 1), klhgB = gath(p2, 2);\n"
"  vec4 zzonR = gath(p3, 0), zzonG = gath(p3, 1), zzonB = gath(p3, 2);\n"
"  vec4 bczzL = bczzB * 0.5 + (bczzR * 0.5 + bczzG); vec4 ijfeL = ijfeB * 0.5 + (ijfeR * 0.5 + ijfeG);\n"
"  vec4 klhgL = klhgB * 0.5 + (klhgR * 0.5 + klhgG); vec4 zzonL = zzonB * 0.5 + (zzonR * 0.5 + zzonG);\n"
"  float bL = bczzL.x, cL = bczzL.y, iL = ijfeL.x, jL = ijfeL.y, fL = ijfeL.z, eL = ijfeL.w;\n"
"  float kL = klhgL.x, lL = klhgL.y, hL = klhgL.z, gL = klhgL.w, oL = zzonL.z, nL = zzonL.w;\n"
"  vec2 dir = vec2(0.0); float len = 0.0;\n"
"  setF(dir, len, pp, true, false, false, false, bL, eL, fL, gL, jL);\n"
"  setF(dir, len, pp, false, true, false, false, cL, fL, gL, hL, kL);\n"
"  setF(dir, len, pp, false, false, true, false, fL, iL, jL, kL, nL);\n"
"  setF(dir, len, pp, false, false, false, true, gL, jL, kL, lL, oL);\n"
"  vec2 dir2 = dir * dir; float dirR = dir2.x + dir2.y; bool zro = dirR < (1.0 / 32768.0);\n"
"  dirR = rsqLo(dirR); dirR = zro ? 1.0 : dirR; dir.x = zro ? 1.0 : dir.x; dir *= vec2(dirR);\n"
"  len = len * 0.5; len *= len;\n"
"  float stretch = (dir.x * dir.x + dir.y * dir.y) * rcpLo(max(abs(dir.x), abs(dir.y)));\n"
"  vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 + (-0.5) * len);\n"
"  float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len; float clp = rcpLo(lob);\n"
"  vec3 min4 = min(min(min(vec3(ijfeR.z, ijfeG.z, ijfeB.z), vec3(klhgR.w, klhgG.w, klhgB.w)), vec3(ijfeR.y, ijfeG.y, ijfeB.y)), vec3(klhgR.x, klhgG.x, klhgB.x));\n"
"  vec3 max4 = max(max(max(vec3(ijfeR.z, ijfeG.z, ijfeB.z), vec3(klhgR.w, klhgG.w, klhgB.w)), vec3(ijfeR.y, ijfeG.y, ijfeB.y)), vec3(klhgR.x, klhgG.x, klhgB.x));\n"
"  vec3 aC = vec3(0.0); float aW = 0.0;\n"
"  tapF(aC, aW, vec2( 0.0,-1.0) - pp, dir, len2, lob, clp, vec3(bczzR.x, bczzG.x, bczzB.x));\n"
"  tapF(aC, aW, vec2( 1.0,-1.0) - pp, dir, len2, lob, clp, vec3(bczzR.y, bczzG.y, bczzB.y));\n"
"  tapF(aC, aW, vec2(-1.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijfeR.x, ijfeG.x, ijfeB.x));\n"
"  tapF(aC, aW, vec2( 0.0, 1.0) - pp, dir, len2, lob, clp, vec3(ijfeR.y, ijfeG.y, ijfeB.y));\n"
"  tapF(aC, aW, vec2( 0.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijfeR.z, ijfeG.z, ijfeB.z));\n"
"  tapF(aC, aW, vec2(-1.0, 0.0) - pp, dir, len2, lob, clp, vec3(ijfeR.w, ijfeG.w, ijfeB.w));\n"
"  tapF(aC, aW, vec2( 1.0, 1.0) - pp, dir, len2, lob, clp, vec3(klhgR.x, klhgG.x, klhgB.x));\n"
"  tapF(aC, aW, vec2( 2.0, 1.0) - pp, dir, len2, lob, clp, vec3(klhgR.y, klhgG.y, klhgB.y));\n"
"  tapF(aC, aW, vec2( 2.0, 0.0) - pp, dir, len2, lob, clp, vec3(klhgR.z, klhgG.z, klhgB.z));\n"
"  tapF(aC, aW, vec2( 1.0, 0.0) - pp, dir, len2, lob, clp, vec3(klhgR.w, klhgG.w, klhgB.w));\n"
"  tapF(aC, aW, vec2( 1.0, 2.0) - pp, dir, len2, lob, clp, vec3(zzonR.z, zzonG.z, zzonB.z));\n"
"  tapF(aC, aW, vec2( 0.0, 2.0) - pp, dir, len2, lob, clp, vec3(zzonR.w, zzonG.w, zzonB.w));\n"
"  o_color = vec4(min(max4, max(min4, aC * vec3(1.0 / aW))), 1.0);\n"
"}\n";

/* RCAS (FsrRcasF, 32 bits) : FSR_RCAS_LIMIT = 0.25 - 1/16, u_sharp = exp2(-netteté en crans) comme FsrRcasCon ; sans débruitage. */
static const char* FSR1_RCAS_FS =
"#version 330 core\n"
"out vec4 o_color;\n"
"uniform sampler2D u_tex;\n"
"uniform float u_sharp;\n"
"uniform vec2 u_org;\n"
"float rcpMed(float a){ float b = uintBitsToFloat(uint(0x7ef19fff) - floatBitsToUint(a)); return b * (-b * a + 2.0); }\n"
"vec3 ld(ivec2 p){ return texelFetch(u_tex, clamp(p, ivec2(0), textureSize(u_tex, 0) - 1), 0).rgb; }\n"
"void main(){\n"
"  ivec2 sp = ivec2(floor(gl_FragCoord.xy - u_org));\n"
"  vec3 b = ld(sp + ivec2(0, -1)), d = ld(sp + ivec2(-1, 0)), e = ld(sp), f = ld(sp + ivec2(1, 0)), h = ld(sp + ivec2(0, 1));\n"
"  vec3 mn4 = min(min(min(b, d), f), h), mx4 = max(max(max(b, d), f), h);\n"
"  vec2 peakC = vec2(1.0, -1.0 * 4.0);\n"
"  vec3 hitMin = min(mn4, e) * (1.0 / (4.0 * mx4));\n"
"  vec3 hitMax = (peakC.x - max(mx4, e)) * (1.0 / (4.0 * mn4 + peakC.y));\n"
"  vec3 lobeRGB = max(-hitMin, hitMax);\n"
"  float lobe = max(-(0.25 - (1.0 / 16.0)), min(max(max(lobeRGB.r, lobeRGB.g), lobeRGB.b), 0.0)) * u_sharp;\n"
"  float rcpL = rcpMed(4.0 * lobe + 1.0);\n"
"  o_color = vec4((lobe * b + lobe * d + lobe * h + lobe * f + e) * rcpL, 1.0);\n"
"}\n";

#endif
