#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float uQuadW;
    float uQuadH;
    float uCoverW;
    float uCoverH;
    float uRadius;
    float uTime;
    float uBass;
    float uMid;
    float uHigh;
    float uBeat;
    float uImpact;
    float uSaturation;
    float uActive;
    vec4 uAccent;
};

float sdRoundedBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

vec3 hueShift(vec3 col, float angle) {
    const vec3 k = vec3(0.57735, 0.57735, 0.57735);
    float c = cos(angle);
    float s = sin(angle);
    return col * c + cross(k, col) * s + k * dot(k, col) * (1.0 - c);
}

void main() {
    vec2 quadSize = max(vec2(uQuadW, uQuadH), vec2(1.0));
    vec2 coverHalf = max(vec2(uCoverW, uCoverH) * 0.5, vec2(1.0));
    vec2 p = (qt_TexCoord0 - 0.5) * quadSize;

    // Exact concentric rounded-square signed distance (strictly architectural, zero wobble).
    float d = sdRoundedBox(p, coverHalf, uRadius);
    float theta = atan(p.y, p.x);

    float energy = clamp(uBass * 0.50 + uMid * 0.30 + uHigh * 0.20, 0.0, 1.0);
    float beatLift = clamp(uBeat * 0.65 + uImpact * 0.55, 0.0, 1.0) * uActive;

    // Refined cover-accent palette blended with luminous pearl-white specular glass.
    vec3 baseCol = uAccent.rgb;
    float luma = dot(baseCol, vec3(0.299, 0.587, 0.114));
    vec3 accentCol = mix(vec3(luma), baseCol, clamp(uSaturation * 1.05, 0.20, 1.55));
    vec3 softPrism = hueShift(accentCol, 0.32);
    vec3 rimTint = mix(accentCol, softPrism, 0.30 + 0.20 * sin(theta * 2.0 + uTime * 0.4));

    // Slow, poised opposing specular light sweep (like sunlight gliding across a sapphire watch crystal).
    float sweep = 0.5 + 0.5 * cos(theta * 2.0 - uTime * 0.55);
    float sheenBroad = pow(sweep, 1.8);
    float sheenCrest = pow(sweep, 5.5);

    // Secondary soft counter-glint at a gentle phase offset for organic liquid-glass depth.
    float counterSweep = 0.5 + 0.5 * cos(theta * 2.0 + uTime * 0.35 + 1.5708);
    float sheenSub = pow(counterSweep, 3.2) * 0.42;

    // 1) Razor-crisp 1 px diamond-cut glass chamfer hugging the exact sleeve rim (d == 0).
    float bevel = exp(-(d * d) / (0.72 * 0.72));
    float bevelIntensity = bevel * (0.14 + (0.20 + 0.26 * beatLift) * sheenBroad + 0.30 * sheenCrest * (0.45 + 0.55 * uActive));
    vec3 bevelCol = mix(rimTint, vec3(1.0, 0.995, 0.99), 0.48 + 0.42 * sheenCrest);

    // 2) Tight, restrained optical refraction bloom right on the lit chamfer crests (<= 7 px, never bloats).
    float contactGlow = exp(-(max(d, 0.0) * max(d, 0.0)) / (5.8 * 5.8)) * smoothstep(-0.6, 0.8, d);
    float glowIntensity = contactGlow * (0.04 + 0.14 * beatLift + 0.07 * energy * uActive) * (sheenBroad * 0.85 + sheenSub);
    vec3 glowCol = mix(accentCol, vec3(1.0), 0.22);

    // 3) Ultra-fine concentric precision outer hairline (0.75 px) floating 5.5..8 px outside the sleeve.
    //    Strictly parallel & straight; illuminated only along the two graceful sweeping diagonal arcs
    //    so it reads like fine Swiss watch / museum acrylic framing rather than a heavy box.
    float gap = 5.5 + uActive * (1.2 + uBeat * 2.4 + uImpact * 1.6);
    float dHair = d - gap;
    float hairLine = exp(-(dHair * dHair) / (0.68 * 0.68));
    float hairMask = pow(sweep, 2.2) + sheenSub * 0.55;
    float hairIntensity = hairLine * hairMask * uActive * (0.16 + 0.34 * beatLift + 0.14 * energy);
    vec3 hairCol = mix(rimTint, vec3(1.0, 0.995, 0.99), 0.38 + 0.46 * sheenCrest);

    // Keep the album cover interior 100% pure and fade cleanly well before quad edges.
    float outsideMask = smoothstep(-0.9, 0.35, d);
    float maxPad = min((quadSize.x - uCoverW), (quadSize.y - uCoverH)) * 0.5;
    float edgeFade = 1.0 - smoothstep(max(4.0, maxPad - 5.0), max(5.0, maxPad - 0.5), d);

    vec3 col = bevelCol * bevelIntensity + glowCol * glowIntensity + hairCol * hairIntensity;
    float alpha = clamp((bevelIntensity + glowIntensity + hairIntensity) * outsideMask * edgeFade, 0.0, 1.0);

    // Premultiplied alpha output for Qt Quick scene graph.
    fragColor = vec4(col * outsideMask * edgeFade, alpha) * qt_Opacity;
}
