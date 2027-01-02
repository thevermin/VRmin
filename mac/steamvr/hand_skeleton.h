#pragma once
// For driver_vrmin.cpp and burrow/steamvr/input.cpp (after including OpenVR, and with «using namespace vr»)
// ---- the hand's skeleton (SteamVR's 31 bones) from the Quest's 26 OpenXR joints ----
// SteamVR wants each bone relative to its parent, in its own axes for each bone (different for each hand); the wrist and
// the 5 «aux» bones relative to the device's pose. Which axes go where is ALVR's conversion (MIT, see
// mac/app/recursos/LICENCIAS_DE_TERCEROS.md).
struct Q { double x, y, z, w; };
static Q qmul(const Q &a, const Q &b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static Q qconj(const Q &a) { return {-a.x, -a.y, -a.z, a.w}; }
static void qrot(const Q &q, const double v[3], double out[3]) {
  Q r = qmul(qmul(q, {v[0], v[1], v[2], 0}), qconj(q));
  out[0] = r.x; out[1] = r.y; out[2] = r.z;
}
struct BonePose { Q q; double p[3]; };
static VRBoneTransform_t bone(const BonePose &b) {
  VRBoneTransform_t t;
  t.position = {{(float)b.p[0], (float)b.p[1], (float)b.p[2], 1.f}};
  t.orientation = {(float)b.q.w, (float)b.q.x, (float)b.q.y, (float)b.q.z};
  return t;
}
// dev: the device's pose (x y z, x y z w), as SteamVR has it
static void hand_skeleton(bool left, const double dev[7], const float j[26][7], VRBoneTransform_t out[31]) {
  BonePose g[26];
  for (int i = 0; i < 26; i++) g[i] = {{j[i][3], j[i][4], j[i][5], j[i][6]}, {j[i][0], j[i][1], j[i][2]}};
  const Q devQ = {dev[3], dev[4], dev[5], dev[6]}, devInv = qconj(devQ);
  // (rotations: ALVR's Euler angles as quaternions)
  const Q wristFix = {0.5, -0.5, 0.5, 0.5};                                   // YXZ (-90°, 90°, 0)
  const Q rootFix = left ? Q{0.7071068, 0.7071068, 0, 0} : Q{0.7071068, -0.7071068, 0, 0};   // XZY (180°, ∓90°, 0)
  const Q auxFix = left ? Q{0.5, -0.5, 0.5, 0.5} : Q{-0.5, 0.5, 0.5, 0.5};    // YXZ (∓90°, ±90°, 0)
  auto fromDevice = [&](const BonePose &b) {   // a joint relative to the device
    BonePose r;
    r.q = qmul(qmul(devInv, b.q), rootFix);
    double d[3] = {b.p[0] - dev[0], b.p[1] - dev[1], b.p[2] - dev[2]};
    qrot(devInv, d, r.p);
    return r;
  };
  auto local = [&](const BonePose &parent, const BonePose &cur) {   // a joint relative to its parent, in SteamVR's axes
    const Q pinv = qconj(parent.q), o = qmul(pinv, cur.q);
    double d[3] = {cur.p[0] - parent.p[0], cur.p[1] - parent.p[1], cur.p[2] - parent.p[2]}, p[3];
    qrot(pinv, d, p);
    BonePose r;
    if (left) { r.q = {-o.z, -o.y, -o.x, o.w}; r.p[0] = -p[2]; r.p[1] = -p[1]; r.p[2] = -p[0]; }
    else { r.q = {o.z, o.y, -o.x, o.w}; r.p[0] = p[2]; r.p[1] = p[1]; r.p[2] = -p[0]; }
    return r;
  };
  const BonePose wrist = {qmul(g[1].q, wristFix), {g[1].p[0], g[1].p[1], g[1].p[2]}};
  out[0] = bone({{0, 0, 0, 1}, {0, 0, 0}});   // (the root: the device itself)
  out[1] = bone(fromDevice(g[1]));
  // thumb (2-5) from the wrist; each other finger (index 6-10, middle 11-15, ring 16-20, little 21-25) from the wrist
  // through its metacarpal to its tip
  for (int f = 0; f < 5; f++) {
    const int first = f == 0 ? 2 : 6 + (f - 1) * 5, last = f == 0 ? 5 : first + 4;
    out[first] = bone(local(wrist, g[first]));
    for (int i = first + 1; i <= last; i++) out[i] = bone(local(g[i - 1], g[i]));
  }
  // aux bones: the last joint of each finger, relative to the device
  const int aux[5] = {4, 9, 14, 19, 24};
  for (int f = 0; f < 5; f++) {
    BonePose b = fromDevice(g[aux[f]]);
    b.q = qmul(b.q, auxFix);
    out[26 + f] = bone(b);
  }
}
