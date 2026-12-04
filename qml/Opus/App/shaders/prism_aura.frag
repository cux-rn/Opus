#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float uTime;
    float uBass;
    float uMid;
    float uHigh;
    float uBeat;
    float uSaturation;
    vec4 uAccent;
};

vec3 hueShift(vec3 col, float angle) {
    const vec3 k = vec3(0.57735, 0.57735, 0.57735);
    float c = cos(angle);
    float s = sin(angle);
    return col * c + cross(k, col) * s + k * dot(k, col) * (1.0 - c);
}

void main() {
    vec2 p = qt_TexCoord0 * 2.0 - 1.0;
    float r = length(p);
    float theta = atan(p.y, p.x);

    // Harmonic audio-reactive polar ripples driven by bass, mid, treble, and beat impulse.
    float w1 = sin(theta * 3.0 + uTime * 1.4) * (0.032 + 0.055 * uBass);
    float w2 = cos(theta * 5.0 - uTime * 2.1) * (0.018 + 0.042 * uMid);
    float w3 = sin(theta * 9.0 + uTime * 3.2) * (0.008 + 0.025 * uHigh);
    float ringR = 0.55 + w1 + w2 + w3 + uBeat * 0.055;

    float distToRing = abs(r - ringR);
    float coreRibbon = exp(-distToRing * (18.0 - 5.0 * uBeat));
    float softAura = exp(-max(0.0, r - 0.44) * 5.2) * smoothstep(0.38, 0.54, r);

    // Secondary outer harmonic prism halo expanding on beat hits.
    float outerR = 0.68 + uBeat * 0.11 + sin(theta * 4.0 - uTime * 1.7) * (0.02 + 0.035 * uMid);
    float outerHalo = exp(-abs(r - outerR) * 26.0) * (0.35 + 0.65 * uHigh + 0.5 * uBeat);

    // Iridescent chromatic dispersion derived from the track's OKLab cover accent.
    vec3 baseCol = max(uAccent.rgb, vec3(0.18));
    vec3 prismA = clamp(hueShift(baseCol, 0.55 * sin(theta * 2.0 + uTime * 0.9)), 0.0, 1.0);
    vec3 prismB = clamp(hueShift(baseCol, 1.45 + 0.45 * cos(theta * 3.0 - uTime * 1.2)), 0.0, 1.0);
    vec3 col = mix(prismA, prismB, 0.5 + 0.5 * sin(theta * 2.0 - r * 5.0 + uTime));

    // Apply user saturation multiplier cleanly around perceptual luminance.
    float lum = dot(col, vec3(0.299, 0.587, 0.114));
    col = clamp(mix(vec3(lum), col, clamp(uSaturation, 0.3, 1.8)), 0.0, 1.0);

    // Feathered outer circular boundary so the shader vanishes smoothly to alpha 0 before the quad edge.
    float edgeMask = 1.0 - smoothstep(0.76, 0.99, r);
    float intensity = (coreRibbon * (0.85 + 0.55 * uBeat) + softAura * (0.42 + 0.35 * uBass) + outerHalo * 0.72) * edgeMask;

    // Hot specular prism highlight along the core wave crest.
    vec3 finalRgb = col * intensity + vec3(1.0) * (coreRibbon * coreRibbon * (0.28 + 0.38 * uBeat) * edgeMask);
    float alpha = clamp(intensity * 0.92, 0.0, 1.0) * qt_Opacity;
    fragColor = vec4(finalRgb * qt_Opacity, alpha);
}
