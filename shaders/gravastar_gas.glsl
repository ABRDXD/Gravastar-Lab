// SPDX-License-Identifier: GPL-3.0-or-later
// Thick glowing gas along a traced path (docs/LOOKS.md, "Volumetric gas").
// GPU twin of src/rendering/gas.cpp: keep the two in step.
//
// Radiative transfer along the ray, camera to source, for gas that emits and
// absorbs but does not scatter:
//   I = integral of g^4 S exp(-tau) dtau,   dtau = kappa rho (nu_gas dlambda).
// g comes from the traced momentum and the circular orbit below the gas. The
// density and source function (where the gas is, how bright) are invented.
// Everything here is float: the path is exact enough before it gets here.
#ifndef GRAVASTAR_GAS_GLSL
#define GRAVASTAR_GAS_GLSL

const float GAS_OPAQUE = 0.003; // gas_opaque in gas.hpp

struct GasModel {
    float mass, spin, inner, outer, thickness, depth, stride, time;
};
struct GasState {
    float light, heat, through; // I, integral of heat dI, exp(-tau)
    float offset;               // where the next sample falls, in strides
    float plane_r, plane_phi, plane_g, plane_through; // first midplane crossing
};

float gas_corner(int x, int y, int z) {
    uint h = uint(x) * 0x8da6b343u ^ uint(y) * 0xd8163841u ^ uint(z) * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    h *= 0x5bd1e995u;
    h ^= h >> 14;
    return float(h >> 8) * (1.0 / 16777216.0);
}
float gas_noise(vec3 p) {
    vec3 f = floor(p), t = p - f;
    ivec3 i = ivec3(f);
    float a = mix(gas_corner(i.x, i.y, i.z), gas_corner(i.x + 1, i.y, i.z), t.x);
    float b = mix(gas_corner(i.x, i.y + 1, i.z), gas_corner(i.x + 1, i.y + 1, i.z), t.x);
    float c = mix(gas_corner(i.x, i.y, i.z + 1), gas_corner(i.x + 1, i.y, i.z + 1), t.x);
    float d = mix(gas_corner(i.x, i.y + 1, i.z + 1), gas_corner(i.x + 1, i.y + 1, i.z + 1), t.x);
    return mix(mix(a, b, t.y), mix(c, d, t.y), t.z);
}
// Octaves around 0.
float gas_clouds(vec3 p, int octaves) {
    float sum = 0.0, weight = 0.5, total = 0.0, f = 1.0;
    for (int i = 0; i < octaves; ++i) {
        sum += weight * (gas_noise(p * f + vec3(17.0 * f)) - 0.5);
        total += weight;
        weight *= 0.55;
        f *= 2.03;
    }
    return sum / total;
}
// x: density (about 1 in the midplane), y: brightness factor of the gas.
vec2 gas_density(GasModel m, vec3 p, float R) {
    float zn = p.z / (m.thickness * R);
    if (abs(zn) > 6.0)
        return vec2(0.0, 1.0);
    // Undo the orbital motion of `time`: shear has wound the pattern up.
    float root = sqrt(m.mass);
    float turned = root / (R * sqrt(R) + m.spin * root) * m.time; // Kerr circular orbit
    float co = cos(turned), si = sin(turned);
    float x = (p.x * co + p.y * si) / R, y = (p.y * co - p.x * si) / R;
    float z = p.z * (0.05 / m.thickness);
    float bend = gas_clouds(vec3(R * 0.9, x * 2.5 + 60.0 + z * 0.6, y * 2.5 + 60.0), 3);
    float u = R + 1.1 * bend;
    float clump = gas_clouds(vec3(u * 1.3 + z * 1.1, x * 5.0 + 83.0 + z * 1.7, y * 5.0 + 83.0 - z), 4);
    float tall = clamp(1.0 + 3.0 * clump, 0.25, 2.4); // uneven top
    float level = zn / tall;
    if (abs(level) > 3.0)
        return vec2(0.0, 1.0);
    float thread = gas_clouds(vec3(u * 7.0 + z * 5.0, x * 2.6 + 71.0 + z * 3.0, y * 2.6 + 71.0 - z * 3.0), 5);
    float edge = clamp((m.outer - R) / (m.outer - m.inner) / 0.75, 0.0, 1.0);
    float density = exp(-0.5 * level * level + 13.0 * thread + 9.0 * clump) * pow(edge, 1.6) *
                    clamp((R - m.inner) / 0.25, 0.0, 1.0);
    return vec2(density, clamp(exp(10.0 * thread + 7.0 * clump), 0.05, 8.0));
}
// Point and velocity of a stereographic state on Cartesian-like axes
// r (sin theta cos phi, sin theta sin phi, cos theta).
void gas_place(REAL y[8], REAL d[8], bool north, out vec3 p, out vec3 v) {
    vec2 a = vec2(y[2], y[3]), da = vec2(d[2], d[3]);
    float k = 2.0 / (1.0 + dot(a, a)), dk = -k * k * dot(a, da), side = north ? 1.0 : -1.0;
    vec3 n = vec3(k * a, side * (k - 1.0)), dn = vec3(dk * a + k * da, side * dk);
    p = float(y[1]) * n;
    v = float(d[1]) * n + float(y[1]) * dn;
}
// Cubic through both ends of a step with their rates; w from 0 to 1.
vec3 gas_path(vec3 a, vec3 va, vec3 b, vec3 vb, float h, float w) {
    float w2 = w * w, w3 = w2 * w;
    return (2.0 * w3 - 3.0 * w2 + 1.0) * a + (w3 - 2.0 * w2 + w) * h * va + (3.0 * w2 - 2.0 * w3) * b +
           (w3 - w2) * h * vb;
}
// Photon frequency seen by gas on the circular orbit of the exterior (Kerr)
// metric in the midplane.
float gas_frequency(GasModel m, float R, float pt, float axial) {
    float omega = sqrt(m.mass) / (R * sqrt(R) + m.spin * sqrt(m.mass));
    float c = 2.0 * m.mass / R, turn = 1.0 - m.spin * omega;
    float ut = 1.0 / sqrt(1.0 - (R * R + m.spin * m.spin) * omega * omega - c * turn * turn);
    return abs(pt + omega * axial) * ut;
}
void gas_cross(GasModel m, inout GasState s, vec3 p, float pt, float axial) {
    s.plane_r = length(p.xy);
    s.plane_phi = atan(p.y, p.x);
    s.plane_g = 1.0 / gas_frequency(m, s.plane_r, pt, axial);
    s.plane_through = s.through;
}
// Adds the gas on one accepted step from y (rates d) to z (rates e), length h.
void gas_step(GasModel m, inout GasState s, REAL y[8], REAL d[8], REAL z[8], REAL e[8], REAL step_length,
              bool north) {
    if (s.through < GAS_OPAQUE || (float(y[1]) < m.inner && float(z[1]) < m.inner))
        return;
    vec3 a, va, b, vb;
    gas_place(y, d, north, a, va);
    gas_place(z, e, north, b, vb);
    float top = 6.0 * m.thickness * max(length(a.xy), length(b.xy)) + 0.2;
    if (min(a.z, b.z) > top || max(a.z, b.z) < -top)
        return;
    float h = float(step_length), span = length(b - a), rate = span / h; // length per affine step
    float ds = m.stride * max(1.0, length(a.xy) / 8.0);
    float pt = float(y[4]), axial = float(y[2] * y[7] - y[3] * y[6]);
    float at = s.offset * ds;
    // First crossing of the midplane, found on the curve itself so that it
    // does not depend on where the samples fall.
    float crossing = 2.0 * span;
    vec3 plane = vec3(0.0);
    if (s.plane_r == 0.0 && a.z * b.z < 0.0) {
        // False position: steps are short, so the curve is nearly straight.
        float low = 0.0, high = 1.0, below = a.z, above = b.z, w = 0.0;
        for (int i = 0; i < 5; ++i) {
            w = low + (high - low) * below / (below - above);
            plane = gas_path(a, va, b, vb, h, w);
            if (plane.z * a.z > 0.0) { low = w; below = plane.z; } else { high = w; above = plane.z; }
        }
        float R = length(plane.xy);
        if (R > m.inner && R < m.outer)
            crossing = w * span;
    }
    for (; at < span && s.through > GAS_OPAQUE; at += ds) {
        if (at > crossing) {
            crossing = 2.0 * span;
            gas_cross(m, s, plane, pt, axial);
        }
        vec3 p = gas_path(a, va, b, vb, h, at / span);
        float R = length(p.xy);
        if (R <= m.inner || R >= m.outer)
            continue;
        float nu = gas_frequency(m, R, pt, axial), g = 1.0 / nu;
        vec2 gas = gas_density(m, p, R);
        if (gas.x <= 0.0)
            continue;
        float kappa = m.depth * sqrt(m.inner / R) / (2.5 * m.thickness * R);
        float kept = exp(-kappa * gas.x * nu * ds / rate);
        float q = m.inner / R, g2 = g * g;
        float light = s.through * (1.0 - kept) * gas.y * g2 * g2 * q * q * q;
        s.light += light;
        s.heat += light * g * pow(q, 0.75);
        s.through *= kept;
    }
    if (crossing <= span && s.through > GAS_OPAQUE)
        gas_cross(m, s, plane, pt, axial);
    s.offset = (at - span) / ds;
}
#endif
