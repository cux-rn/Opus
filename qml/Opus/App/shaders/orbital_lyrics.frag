#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float uAspect;
    float uPhase;        // continuous turns; decreasing uPhase glides front hemisphere left -> right
    float uRingRadius;
    float uHalfHeight;
    float uPitch;
    float uRoll;
    float uCamDist;
    float uFovScale;
    float uPass;         // 0.0 = back hemisphere (behind Beat Orb), 1.0 = front hemisphere (in front of Beat Orb)
    float uBeat;         // 0..1 beat pulse intensity
    float uAlphaA;       // independent fade for Slot A (u in [0.0, 0.5])
    float uAlphaB;       // independent fade for Slot B (u in [0.5, 1.0])
    float uPresence;     // 0..1 smooth whole-ring entrance/exit presence
    float uFrontOpacity; // 0.25..1.00 front hemisphere glass opacity
    float uBackOpacity;  // 0.00..1.00 back hemisphere preview opacity
    float uGlowStrength; // 0.00..2.00 neon halo & beat shimmer multiplier
    float uShowRails;    // 0.0 or 1.0 luminous orbital rail hairlines
    vec4 uAccent;
};

layout(binding = 1) uniform sampler2D uSourceA;
layout(binding = 2) uniform sampler2D uSourceB;

vec3 rotX(vec3 v, float a) {
    float c = cos(a);
    float s = sin(a);
    return vec3(v.x, v.y * c - v.z * s, v.y * s + v.z * c);
}

vec3 rotZ(vec3 v, float a) {
    float c = cos(a);
    float s = sin(a);
    return vec3(v.x * c - v.y * s, v.x * s + v.y * c, v.z);
}

vec4 sampleSlot(float uFull, float v, out float slotAlpha) {
    if (uFull < 0.5) {
        slotAlpha = uAlphaA;
        return texture(uSourceA, vec2(uFull * 2.0, v));
    } else {
        slotAlpha = uAlphaB;
        return texture(uSourceB, vec2((uFull - 0.5) * 2.0, v));
    }
}

vec4 sampleSlotLod(float uFull, float v, float lod, out float slotAlpha) {
    if (uFull < 0.5) {
        slotAlpha = uAlphaA;
        return textureLod(uSourceA, vec2(uFull * 2.0, v), lod);
    } else {
        slotAlpha = uAlphaB;
        return textureLod(uSourceB, vec2((uFull - 0.5) * 2.0, v), lod);
    }
}

// Smooth, mosaic-free optical depth-of-field sampler for the back hemisphere.
// Uses explicit hardware trilinear mipmap LODs (`textureLod`) instead of implicit `dFdx/dFdy`
// derivatives (which jump to coarse blocky mip levels across curved cylinder seams) paired with
// 4 tight sub-pixel diagonal taps for a silky frosted-glass blur without cross-ghosting.
vec4 sampleSlotBlurred(float uFull, float v, float du, float dv, out float slotAlpha) {
    float a0 = 0.0;
    vec4 c0 = sampleSlotLod(uFull, v, 0.70, a0);
    slotAlpha = a0;
    float a1, a2, a3, a4;
    vec4 c1 = sampleSlotLod(fract(uFull - du), clamp(v - dv, 0.0, 1.0), 1.15, a1);
    vec4 c2 = sampleSlotLod(fract(uFull + du), clamp(v - dv, 0.0, 1.0), 1.15, a2);
    vec4 c3 = sampleSlotLod(fract(uFull - du), clamp(v + dv, 0.0, 1.0), 1.15, a3);
    vec4 c4 = sampleSlotLod(fract(uFull + du), clamp(v + dv, 0.0, 1.0), 1.15, a4);
    return c0 * (0.40 * a0) + c1 * (0.15 * a1) + c2 * (0.15 * a2) + c3 * (0.15 * a3) + c4 * (0.15 * a4);
}

vec4 shadeHit(vec3 roLocal, vec3 rdLocal, vec3 roWorld, vec3 rdWorld, float t, bool isBackWall) {
    if (t <= 0.05) {
        return vec4(0.0);
    }
    vec3 hitL = roLocal + rdLocal * t;
    float v = 0.5 - hitL.y / max(2.0 * uHalfHeight, 1e-4);
    if (v < 0.0 || v > 1.0) {
        return vec4(0.0);
    }

    float hitWorldZ = roWorld.z + rdWorld.z * t;
    bool inFrontOfOrb = (hitWorldZ >= 0.0);
    if (uPass >= 0.5 && !inFrontOfOrb) {
        return vec4(0.0);
    }
    if (uPass < 0.5 && inFrontOfOrb) {
        return vec4(0.0);
    }

    // Full 360-degree cylinder angle: theta = 0 dead front-center, increases left -> right.
    // uFull in [0.0, 0.5) = Slot A, [0.5, 1.0) = Slot B.
    float theta = atan(hitL.x, hitL.z);
    float uFull = fract(theta / 6.28318530718 + uPhase);

    // Smooth grazing-angle Fresnel fade near cylinder left/right silhouette edges.
    vec2 cylNorm = normalize(hitL.xz);
    vec2 viewDir2 = normalize(-rdLocal.xz);
    float facing = abs(dot(cylNorm, viewDir2));
    float edgeSoft = smoothstep(0.02, 0.26, facing);

    // Vertical band feathering for razor-clean ribbon top/bottom edges.
    float vEdge = smoothstep(0.0, 0.06, v) * smoothstep(1.0, 0.94, v);

    // Sample active hemisphere texture: crisp frosted glass in front, 5-tap DoF bokeh behind orb.
    // On the front hemisphere, sample hardware mipmaps via `textureLod` for a mathematically smooth,
    // zero-ghosting iOS Lock-Screen Gaussian optical shadow (invisible on dark areas, crystal-clear
    // legibility even over pure-white / pastel album covers!).
    float slotAlpha = 0.0;
    vec4 tex = vec4(0.0);
    vec4 glowTex = vec4(0.0);
    float tightShadow = 0.0;
    float wideShadow = 0.0;
    if (!inFrontOfOrb || isBackWall) {
        tex = sampleSlotBlurred(uFull, v, 0.00045, 0.0036, slotAlpha);
        float aTmp = 0.0;
        glowTex = sampleSlotLod(uFull, v, 2.2, aTmp) * aTmp;
    } else {
        vec4 raw = sampleSlot(uFull, v, slotAlpha);
        tex = raw * slotAlpha;
        float aTmp = 0.0;
        // Hardware-filtered mipmap halo + 2-scale silky Gaussian contact & ambient shadow (zero ghosting!)
        glowTex = sampleSlotLod(uFull, v, 2.2, aTmp) * aTmp;
        float sDrop = sampleSlotLod(uFull, clamp(v - 0.012, 0.0, 1.0), 2.5, aTmp).a * aTmp;
        float sCore = sampleSlotLod(uFull, v, 2.8, aTmp).a * aTmp;
        tightShadow = clamp(sDrop * 0.55 + sCore * 0.45, 0.0, 1.0);
        wideShadow = sampleSlotLod(uFull, clamp(v - 0.008, 0.0, 1.0), 4.0, aTmp).a * aTmp;
    }

    // Depth factor: 1.0 at closest front apex, 0.0 at farthest back apex behind the Beat Orb.
    float depth01 = clamp((hitWorldZ + uRingRadius) / max(2.0 * uRingRadius, 1e-4), 0.0, 1.0);
    float centerFocus = pow(depth01, 0.80);

    // Where the front ribbon sweeps directly across the bright un-dimmed Beat Orb cover
    float orbOverlap = inFrontOfOrb
        ? (1.0 - smoothstep(0.24, 0.72, abs(hitL.x) / max(uRingRadius, 1e-4)))
        : 0.0;

    float textAlpha = tex.a;
    float haloAlpha = max(0.0, glowTex.a - tex.a * 0.50) * (0.42 + uBeat * 0.36) * uGlowStrength;

    vec3 accentBright = mix(uAccent.rgb, vec3(1.0), 0.44);
    vec3 frontTint = mix(vec3(1.0), accentBright, clamp(0.11 + uBeat * 0.10 * uGlowStrength, 0.0, 0.45));
    vec3 backTint = mix(vec3(0.84, 0.89, 0.98), accentBright, 0.46);
    vec3 glyphRgb = mix(backTint, frontTint, centerFocus);
    if (tex.a > 0.01) {
        vec3 unpremul = clamp(tex.rgb / tex.a, 0.0, 1.0);
        glyphRgb *= mix(vec3(1.0), unpremul, 0.85);
    }

    // Airy translucent glass: front & back opacities are both live-tunable, with subtle clarity
    // reinforcement right across the bright orb core.
    float frontOp = clamp(uFrontOpacity + 0.10 * orbOverlap + uBeat * 0.09 * uGlowStrength, 0.0, 1.0);
    float backOp = clamp(uBackOpacity, 0.0, 1.0);
    float depthOpacity = mix(backOp, frontOp, centerFocus);
    if (!inFrontOfOrb) {
        depthOpacity *= 0.88;
    }

    // Whisper-thin luminous orbital rail hairlines anchoring the floating 3D cylinder.
    float railTop = exp(-pow((v - 0.045) * 95.0, 2.0));
    float railBot = exp(-pow((v - 0.955) * 95.0, 2.0));
    float railAlpha = (railTop + railBot) * uShowRails
                    * mix(0.028, 0.10 + uBeat * 0.06, centerFocus)
                    * (0.40 + 0.60 * uGlowStrength) * edgeSoft;

    float mask = edgeSoft * vEdge;
    float textWeight = clamp(textAlpha * depthOpacity * mask, 0.0, 1.0);
    float haloWeight = clamp(haloAlpha * depthOpacity * mask, 0.0, 1.0);

    // Cover-harmonized deep smoked ink (never harsh flat black) for iOS-style optical separation:
    // invisible over dark backgrounds, velvety natural drop-shadow over bright/white covers.
    vec3 shadowRgb = mix(vec3(0.015, 0.020, 0.036), uAccent.rgb * 0.14, 0.25);
    float glyphShadow = clamp((tightShadow * 0.68 + wideShadow * 0.62) * (0.72 + 0.40 * orbOverlap)
                              * centerFocus * mask, 0.0, 0.76);
    // Feather-soft zero-edge smoked veil strictly fading to 0 before band top/bottom edges.
    float vGauss = exp(-pow((v - 0.5) * 3.4, 2.0)) * smoothstep(0.0, 0.18, v) * smoothstep(1.0, 0.82, v);
    float ribbonVeil = vGauss * 0.16 * orbOverlap * centerFocus * edgeSoft * slotAlpha;
    float totalShadowA = clamp(max(glyphShadow, ribbonVeil), 0.0, 0.78);

    // True Porter-Duff Source-Over compositing:
    //   1) Smoked optical shadow & orb veil (bottom)
    //   2) Luminous accent halo
    //   3) Orbital rail hairlines
    //   4) Crisp frosted pearl-white glyph STRICTLY ON TOP (never muddied by shadow!)
    vec3 outRgb = shadowRgb * totalShadowA;
    float outA = totalShadowA;

    float haloA = clamp(haloWeight * 0.62, 0.0, 1.0);
    vec3 haloRgb = accentBright * (haloWeight * 0.76);
    outRgb = haloRgb + outRgb * (1.0 - haloA * 0.55);
    outA = clamp(outA + haloA * (1.0 - outA), 0.0, 1.0);

    vec3 railRgb = mix(vec3(1.0), accentBright, 0.65) * railAlpha;
    outRgb = railRgb + outRgb * (1.0 - railAlpha);
    outA = clamp(railAlpha + outA * (1.0 - railAlpha), 0.0, 1.0);

    outRgb = glyphRgb * textWeight + outRgb * (1.0 - textWeight);
    outA = clamp(textWeight + outA * (1.0 - textWeight), 0.0, 1.0);

    float finalScale = uPresence * qt_Opacity;
    return vec4(outRgb * finalScale, outA * finalScale);
}

void main() {
    vec2 p = vec2((qt_TexCoord0.x - 0.5) * uAspect, 0.5 - qt_TexCoord0.y) * 2.0;

    vec3 roW = vec3(0.0, 0.0, uCamDist);
    vec3 rdW = normalize(vec3(p * uFovScale, -1.0));

    vec3 roL = rotX(rotZ(roW, -uRoll), -uPitch);
    vec3 rdL = rotX(rotZ(rdW, -uRoll), -uPitch);

    float a = dot(rdL.xz, rdL.xz);
    float b = 2.0 * dot(roL.xz, rdL.xz);
    float c = dot(roL.xz, roL.xz) - uRingRadius * uRingRadius;
    float disc = b * b - 4.0 * a * c;

    if (disc <= 0.0 || a < 1e-6) {
        fragColor = vec4(0.0);
        return;
    }

    float s = sqrt(disc);
    float tNear = (-b - s) / (2.0 * a);
    float tFar  = (-b + s) / (2.0 * a);

    vec4 colFar  = shadeHit(roL, rdL, roW, rdW, tFar, true);
    vec4 colNear = shadeHit(roL, rdL, roW, rdW, tNear, false);
    fragColor = colNear + colFar * (1.0 - colNear.a);
}
