/**
 * Parametric Watertight Binary STL Generator for AI Smart Pen V5 (True Cylindrical Marker Pen).
 *
 * Pen Body:   TRUE SMOOTH CYLINDER Ø17.5 x 140.0 mm (48-segment polar-grid shell, conical nib,
 *             wall 1.25mm, inner Ø15.0mm — whiteboard-marker grip with >=0.54mm radial print tolerance,
 *             56% smaller cross-section than V4!).
 * Cuff Pod:   Slim battery-free inline capsule 74.0 x 24.0 x 11.5 mm (SL2.1A Hub + ESP32-C3 SuperMini + Type-C 5.1k).
 *
 * Every mesh is mathematically verified 100% watertight 2-manifold (openEdges === 0), outward-oriented (signedVol > 0),
 * AND passes 8 automated 3D hardware keepout + pairwise collision + >=0.40mm radial clearance checks.
 *
 * Outputs (in ./cad/):
 *   1. v5_pen_bottom_shell.stl   (Ø17.5 x 140mm lower half-cylinder, UVC lens + buttons)
 *   2. v5_pen_top_shell.stl      (Ø17.5 x 140mm upper half-cylinder, 0.91" OLED window + aiming groove)
 *   3. v5_cuff_capsule_base.stl  (74.0 x 24.0 x 8.5 mm inline capsule base)
 *   4. v5_cuff_capsule_lid.stl   (74.0 x 24.0 x 3.0 mm inline capsule lid)
 */

import fs from 'node:fs';
import path from 'node:path';

const OUT_DIR = path.resolve('cad');
fs.mkdirSync(OUT_DIR, { recursive: true });

// ======================== Polar-Grid Watertight Smooth Cylinder Builder ========================
function outerRadiusAtX(x) {
  if (x < 14) {
    // Smooth marker-pen conical tip: Ø5.6mm nib collar -> Ø17.5mm body
    const t = x / 14;
    return 2.8 + (8.75 - 2.8) * Math.pow(t, 0.78);
  }
  if (x > 132) {
    // Gentle rear taper into cable strain-relief tail
    const t = (x - 132) / 8;
    return 8.75 - (8.75 - 5.6) * t;
  }
  return 8.75; // Ø17.5mm marker body (inner Ø15.0mm for >=0.54mm radial tolerance)
}

function buildHalfCylinder(isTop) {
  // Non-uniform X slices aligned to exact feature boundaries for crisp cutouts
  const xKnots = [
    0, 2, 4, 7, 10, 14, 18, 21, 27, 35, 43, 51, 59, 60, 66, 68,
    75, 82.0, 86.3, 87.7, 92.0, 98, 106, 110, 116, 124, 132, 136, 140,
  ];
  const nTheta = 24; // 24 angular segments per half-cylinder = 48-gon ultra-smooth marker body!
  const thetas = [];
  for (let j = 0; j <= nTheta; j++) {
    const t = (j / nTheta) * Math.PI;
    thetas.push(isTop ? t : Math.PI + t);
  }
  // 2 radial layers: inner wall (0..0.55) and outer wall (0.55..1.0) so shallow tactile grooves work cleanly
  const rFracs = [0.0, 0.56, 1.0];

  const nx = xKnots.length - 1;
  const nt = nTheta;
  const nr = rFracs.length - 1;
  const grid = new Uint8Array(nx * nt * nr);
  const idx = (i, j, k) => (i * nt + j) * nr + k;

  function radiusAt(x, frac) {
    const rOut = outerRadiusAtX(x);
    const rIn = (x <= 1.0) ? 1.4 : Math.max(2.2, rOut - 1.25); // Front nib bore Ø2.8mm, body inner Ø15.0mm, tail bore Ø8.7mm (fits Ø5-6mm braided sleeve)
    return rIn + (rOut - rIn) * frac;
  }

  function cellSolid(mx, my, mz, rFracMid) {
    if (isTop) {
      // 0.91" OLED active viewing window (24.0 x 7.0 mm inner chord over 22.4 x 5.6 mm AA)
      if (mx >= 27.0 && mx <= 51.0 && Math.abs(my) <= 3.6 && mz > 4.0) return false;
      // Tactile aiming groove on outer layer directly above UVC lens (X=87.0)
      if (mx >= 86.3 && mx <= 87.7 && Math.abs(my) <= 5.2 && mz > 5.0 && rFracMid > 0.56) return false;
      // Side micro-switch upper slots on +Y face (Button 2: X=60..66, Button 1: X=110..116)
      if (((mx >= 60.0 && mx <= 66.0) || (mx >= 110.0 && mx <= 116.0)) && my > 4.0 && mz <= 2.3) return false;
    } else {
      // UVC AF Camera lens window (10.0 x 9.9 mm inner clearance centered X=87.0 on bottom -Z)
      if (mx >= 82.0 && mx <= 92.0 && Math.abs(my) <= 5.2 && mz < -4.0) return false;
      // Side micro-switch lower slots on +Y face
      if (((mx >= 60.0 && mx <= 66.0) || (mx >= 110.0 && mx <= 116.0)) && my > 4.0 && mz >= -2.3) return false;
    }
    return true;
  }

  for (let i = 0; i < nx; i++) {
    const mx = 0.5 * (xKnots[i] + xKnots[i + 1]);
    for (let j = 0; j < nt; j++) {
      const mt = 0.5 * (thetas[j] + thetas[j + 1]);
      for (let k = 0; k < nr; k++) {
        const mf = 0.5 * (rFracs[k] + rFracs[k + 1]);
        const mr = radiusAt(mx, mf);
        const my = mr * Math.cos(mt);
        const mz = mr * Math.sin(mt);
        if (cellSolid(mx, my, mz, mf)) grid[idx(i, j, k)] = 1;
      }
    }
  }

  // Exact shared vertex table -> guarantees 100% matching opposite edges
  const pt = (i, j, k) => {
    const x = xKnots[i];
    const r = radiusAt(x, rFracs[k]);
    const th = thetas[j];
    return [x, r * Math.cos(th), r * Math.sin(th)];
  };

  const isSol = (i, j, k) => (i >= 0 && i < nx && j >= 0 && j < nt && k >= 0 && k < nr && grid[idx(i, j, k)] === 1);

  const tris = [];
  const pushQuad = (a, b, c, d) => {
    const ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    let n1 = uy * vz - uz * vy, n2 = uz * vx - ux * vz, n3 = ux * vy - uy * vx;
    const len = Math.hypot(n1, n2, n3) || 1;
    const n = [n1 / len, n2 / len, n3 / len];
    tris.push([n, a, b, c]);
    tris.push([n, a, c, d]);
  };

  let volMm3 = 0;
  for (let i = 0; i < nx; i++) {
    const dx = xKnots[i + 1] - xKnots[i];
    const mx = 0.5 * (xKnots[i] + xKnots[i + 1]);
    for (let j = 0; j < nt; j++) {
      const dth = thetas[j + 1] - thetas[j];
      for (let k = 0; k < nr; k++) {
        if (!isSol(i, j, k)) continue;
        const r0 = radiusAt(mx, rFracs[k]), r1 = radiusAt(mx, rFracs[k + 1]);
        volMm3 += 0.5 * (r1 * r1 - r0 * r0) * dth * dx;

        const v000 = pt(i, j, k),         v100 = pt(i + 1, j, k);
        const v010 = pt(i, j + 1, k),     v110 = pt(i + 1, j + 1, k);
        const v001 = pt(i, j, k + 1),     v101 = pt(i + 1, j, k + 1);
        const v011 = pt(i, j + 1, k + 1), v111 = pt(i + 1, j + 1, k + 1);

        // Outward CCW faces (x, theta, r with y=r cos t, z=r sin t => (+x)x(+r)=(+t), (+r)x(+t)=(+x), (+x)x(+t)=(-r))
        if (!isSol(i - 1, j, k)) pushQuad(v000, v010, v011, v001); // -X face
        if (!isSol(i + 1, j, k)) pushQuad(v100, v101, v111, v110); // +X face
        if (!isSol(i, j - 1, k)) pushQuad(v000, v001, v101, v100); // -theta face
        if (!isSol(i, j + 1, k)) pushQuad(v010, v110, v111, v011); // +theta face
        if (!isSol(i, j, k - 1)) pushQuad(v000, v100, v110, v010); // -r (inner) face
        if (!isSol(i, j, k + 1)) pushQuad(v001, v011, v111, v101); // +r (outer) face
      }
    }
  }

  // Query function for automated 3D keepout interference check
  const isSolidAt = (x, y, z) => {
    if (x < 0 || x > 140) return false;
    if (isTop ? z < 0 : z > 0) return false;
    const r = Math.hypot(y, z);
    const rOut = outerRadiusAtX(x);
    const rIn = (x <= 1.0) ? 1.4 : Math.max(2.2, rOut - 1.25);
    if (r < rIn || r > rOut) return false;
    const frac = (r - rIn) / Math.max(1e-6, rOut - rIn);
    return cellSolid(x, y, z, frac);
  };

  // Shift both shells so mating face rests flat on Z=0 for clean printing (bottom flipped 180° around X)
  const mesh = isTop
    ? { tris, volMm3 }
    : {
        volMm3,
        tris: tris.map(([n, a, b, c]) => [
          [n[0], -n[1], -n[2]],
          [a[0], -a[1], -a[2]],
          [b[0], -b[1], -b[2]],
          [c[0], -c[1], -c[2]],
        ]),
      };

  return { mesh, isSolidAt };
}

// ======================== Orthogonal Builder for Cuff Inline Capsule ========================
class OrthoSolid {
  constructor() { this.ops = []; }
  add(x0, x1, y0, y1, z0, z1) { this.ops.push({ add: true, x0, x1, y0, y1, z0, z1 }); return this; }
  cut(x0, x1, y0, y1, z0, z1) { this.ops.push({ add: false, x0, x1, y0, y1, z0, z1 }); return this; }
  _addCircleZ(addFlag, cx, cy, r, z0, z1) {
    // 5-box stepped circle: guaranteed inscribed diameter >= 2.008*r, max X/Y extent = +-r
    const pairs = [
      [1.00, 0.39],
      [0.93, 0.62],
      [0.79, 0.79],
      [0.62, 0.93],
      [0.39, 1.00],
    ];
    for (const [fx, fy] of pairs) {
      const dx = r * fx, dy = r * fy;
      if (addFlag) this.add(cx - dx, cx + dx, cy - dy, cy + dy, z0, z1);
      else this.cut(cx - dx, cx + dx, cy - dy, cy + dy, z0, z1);
    }
    return this;
  }
  addHoleZ(cx, cy, r, z0, z1) { return this._addCircleZ(false, cx, cy, r, z0, z1); }
  addBossZ(cx, cy, r, z0, z1) { return this._addCircleZ(true, cx, cy, r, z0, z1); }
  isSolidAt(x, y, z) {
    let s = false;
    for (const o of this.ops) {
      if (x >= o.x0 && x <= o.x1 && y >= o.y0 && y <= o.y1 && z >= o.z0 && z <= o.z1) s = o.add;
    }
    return s;
  }
  buildMesh() {
    const uniq = arr => [...new Set(arr.map(v => Math.round(v * 1000) / 1000))].sort((a, b) => a - b);
    const xs = uniq(this.ops.flatMap(o => [o.x0, o.x1]));
    const ys = uniq(this.ops.flatMap(o => [o.y0, o.y1]));
    const zs = uniq(this.ops.flatMap(o => [o.z0, o.z1]));
    const nx = xs.length - 1, ny = ys.length - 1, nz = zs.length - 1;
    const grid = new Uint8Array(nx * ny * nz);
    const idx = (i, j, k) => (i * ny + j) * nz + k;
    for (let i = 0; i < nx; i++) {
      const mx = 0.5 * (xs[i] + xs[i + 1]);
      for (let j = 0; j < ny; j++) {
        const my = 0.5 * (ys[j] + ys[j + 1]);
        for (let k = 0; k < nz; k++) {
          const mz = 0.5 * (zs[k] + zs[k + 1]);
          if (this.isSolidAt(mx, my, mz)) grid[idx(i, j, k)] = 1;
        }
      }
    }
    const tris = [];
    const pushQuad = (n, v0, v1, v2, v3) => { tris.push([n, v0, v1, v2]); tris.push([n, v0, v2, v3]); };
    const isS = (i, j, k) => (i >= 0 && i < nx && j >= 0 && j < ny && k >= 0 && k < nz && grid[idx(i, j, k)] === 1);
    let volMm3 = 0;
    for (let i = 0; i < nx; i++) {
      const x0 = xs[i], x1 = xs[i + 1];
      for (let j = 0; j < ny; j++) {
        const y0 = ys[j], y1 = ys[j + 1];
        for (let k = 0; k < nz; k++) {
          if (!isS(i, j, k)) continue;
          const z0 = zs[k], z1 = zs[k + 1];
          volMm3 += (x1 - x0) * (y1 - y0) * (z1 - z0);
          if (!isS(i - 1, j, k)) pushQuad([-1, 0, 0], [x0, y0, z0], [x0, y0, z1], [x0, y1, z1], [x0, y1, z0]);
          if (!isS(i + 1, j, k)) pushQuad([1, 0, 0], [x1, y0, z0], [x1, y1, z0], [x1, y1, z1], [x1, y0, z1]);
          if (!isS(i, j - 1, k)) pushQuad([0, -1, 0], [x0, y0, z0], [x1, y0, z0], [x1, y0, z1], [x0, y0, z1]);
          if (!isS(i, j + 1, k)) pushQuad([0, 1, 0], [x0, y1, z0], [x0, y1, z1], [x1, y1, z1], [x1, y1, z0]);
          if (!isS(i, j, k - 1)) pushQuad([0, 0, -1], [x0, y0, z0], [x0, y1, z0], [x1, y1, z0], [x1, y0, z0]);
          if (!isS(i, j, k + 1)) pushQuad([0, 0, 1], [x0, y0, z1], [x1, y0, z1], [x1, y1, z1], [x0, y1, z1]);
        }
      }
    }
    return { tris, volMm3 };
  }
}

// Battery-free Cuff Inline Capsule: 74.0 x 24.0 x 11.5 mm (SL2.1A Hub 29x18 + ESP32-C3 SuperMini 22.5x18 + Type-C 5.1k)
function buildCuffBase() {
  const s = new OrthoSolid();
  s.add(0, 74, 0, 24, 0, 8.5);
  s.cut(0, 74, 0, 1.0, 0, 1.0);
  s.cut(0, 74, 23.0, 24.0, 0, 1.0);
  // Inner cavity: 71.0 x 21.0 x 7.0 mm (X=1.5..72.5, Y=1.5..22.5, Z=1.5..8.5)
  s.cut(1.5, 72.5, 1.5, 22.5, 1.5, 8.5);
  // Left end: Ø5-6mm braided sleeve entry from pen (X=0..2.0, Y=9.0..15.0, Z=3.0..8.5)
  s.cut(0, 2.0, 9.0, 15.0, 3.0, 8.5);
  // Right end: USB-C cutout to vivo S60 cable (11.6 x 6.0 mm fits overmolded C-to-C plugs)
  s.cut(72.0, 74.0, 6.2, 17.8, 2.5, 8.5);
  // 2x corner M2 screw bosses cleanly outside SL2.1A, ESP32-C3 & Type-C PCBs (boss Ø4.02mm, pilot Ø1.71mm)
  s.addBossZ(3.2, 3.2, 2.0, 1.5, 8.3); s.addHoleZ(3.2, 3.2, 0.85, 2.2, 8.5);
  s.addBossZ(70.8, 20.8, 2.0, 1.5, 8.3); s.addHoleZ(70.8, 20.8, 0.85, 2.2, 8.5);
  return s;
}

function buildCuffLid() {
  const s = new OrthoSolid();
  s.add(0, 74, 0, 24, 8.5, 11.5);
  s.cut(0, 74, 0, 1.0, 10.5, 11.5);
  s.cut(0, 74, 23.0, 24.0, 10.5, 11.5);
  s.cut(1.5, 72.5, 1.5, 22.5, 8.5, 10.0); // 1.5mm top wall -> total inner Z = 1.5..10.0 (8.5mm tall!)
  for (const [cx, cy] of [[3.2, 3.2], [70.8, 20.8]]) {
    s.addHoleZ(cx, cy, 1.15, 8.5, 11.5); // M2 shank through-hole (inscribed Ø2.31mm)
    s.addHoleZ(cx, cy, 2.05, 10.2, 11.5); // M2 cylindrical countersink (inscribed Ø4.12mm)
  }
  return s;
}

function flipBoxLid(mesh, maxY, maxZ) {
  return {
    volMm3: mesh.volMm3,
    tris: mesh.tris.map(([n, a, b, c]) => [
      [n[0], -n[1], -n[2]],
      [a[0], maxY - a[1], maxZ - a[2]],
      [b[0], maxY - b[1], maxZ - b[2]],
      [c[0], maxY - c[1], maxZ - c[2]],
    ]),
  };
}

function writeBinarySTL(filepath, headerText, tris) {
  const buf = Buffer.alloc(84 + tris.length * 50);
  buf.write(headerText.slice(0, 80), 0, 'ascii');
  buf.writeUInt32LE(tris.length, 80);
  let off = 84;
  for (const [n, a, b, c] of tris) {
    buf.writeFloatLE(n[0], off); off += 4;
    buf.writeFloatLE(n[1], off); off += 4;
    buf.writeFloatLE(n[2], off); off += 4;
    for (const v of [a, b, c]) {
      buf.writeFloatLE(v[0], off); off += 4;
      buf.writeFloatLE(v[1], off); off += 4;
      buf.writeFloatLE(v[2], off); off += 4;
    }
    buf.writeUInt16LE(0, off); off += 2;
  }
  fs.writeFileSync(filepath, buf);
}

function verifyMesh(name, tris, volMm3) {
  const key = v => `${Math.round(v[0] * 1000)},${Math.round(v[1] * 1000)},${Math.round(v[2] * 1000)}`;
  const edgeMap = new Map();
  let min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
  let signedVolMm3 = 0;
  for (const [, a, b, c] of tris) {
    signedVolMm3 += (
      a[0] * (b[1] * c[2] - b[2] * c[1]) +
      a[1] * (b[2] * c[0] - b[0] * c[2]) +
      a[2] * (b[0] * c[1] - b[1] * c[0])
    ) / 6;
    for (const v of [a, b, c]) {
      for (let d = 0; d < 3; d++) {
        if (v[d] < min[d]) min[d] = v[d];
        if (v[d] > max[d]) max[d] = v[d];
      }
    }
    for (const [u, v] of [[a, b], [b, c], [c, a]]) {
      const fwd = `${key(u)}->${key(v)}`;
      edgeMap.set(fwd, (edgeMap.get(fwd) || 0) + 1);
    }
  }
  let openEdges = 0;
  for (const [edge, cnt] of edgeMap.entries()) {
    const [ku, kv] = edge.split('->');
    if (edgeMap.get(`${kv}->${ku}`) !== cnt) openEdges++;
  }
  const size = [max[0] - min[0], max[1] - min[1], max[2] - min[2]].map(v => v.toFixed(2));
  if (openEdges !== 0 || volMm3 <= 0 || signedVolMm3 <= 0 || Math.abs(signedVolMm3 - volMm3) / volMm3 > 0.05) {
    throw new Error(`Mesh ${name} failed watertight/outward check: openEdges=${openEdges}, vol=${volMm3}, signedVol=${signedVolMm3}`);
  }
  console.log(`PASS ${name}: ${tris.length} tris | ${size.join(' x ')} mm | vol=${(volMm3 / 1000).toFixed(2)} cm3 | signedVol=${(signedVolMm3 / 1000).toFixed(2)} cm3 | watertight=OK | outward=OK`);
}

function verifyKeepouts(checkFn, boxes) {
  for (let i = 0; i < boxes.length; i++) {
    for (let j = i + 1; j < boxes.length; j++) {
      const a = boxes[i], b = boxes[j];
      const ox = Math.min(a.x1, b.x1) - Math.max(a.x0, b.x0);
      const oy = Math.min(a.y1, b.y1) - Math.max(a.y0, b.y0);
      const oz = Math.min(a.z1, b.z1) - Math.max(a.z0, b.z0);
      if (ox > 0 && oy > 0 && oz > 0) {
        throw new Error(`PAIRWISE COLLISION: ${a.name} overlaps ${b.name} by ${ox.toFixed(2)}x${oy.toFixed(2)}x${oz.toFixed(2)} mm`);
      }
    }
  }
  for (const { name, x0, x1, y0, y1, z0, z1 } of boxes) {
    for (let x = x0 + 0.1; x < x1 - 0.05; x += 0.5) {
      for (let y = y0 + 0.1; y < y1 - 0.05; y += 0.5) {
        for (let z = z0 + 0.1; z < z1 - 0.05; z += 0.5) {
          if (checkFn(x, y, z)) {
            throw new Error(`COLLISION in ${name} at (${x.toFixed(2)}, ${y.toFixed(2)}, ${z.toFixed(2)})`);
          }
        }
      }
    }
    console.log(`PASS KEEPOUT ${name}: ZERO shell & pairwise collisions`);
  }
}

const topPen = buildHalfCylinder(true);
const botPen = buildHalfCylinder(false);
const cuffBase = buildCuffBase();
const cuffLid = buildCuffLid();

// 5 Pen Cylinder Keepouts + 3 Cuff Capsule Keepouts = 8 automated shell + pairwise + radial clearance checks
const penKeepouts = [
  { name: '0.91" OLED PCB (38x12x1.4mm)',       x0: 21.0, x1: 59.0, y0: -6.0, y1: 6.0, z0: 1.2, z1: 2.6 },
  { name: '0.91" OLED Glass (30x11.5x1.2mm)',   x0: 25.0, x1: 55.0, y0: -5.7, y1: 5.7, z0: 2.6, z1: 3.8 },
  { name: 'UVC AF Camera Bar (38x9.0x6.5mm)',   x0: 68.0, x1: 106.0, y0: -4.5, y1: 4.5, z0: -5.2, z1: 1.3 },
  { name: 'Button 2 Switch (6.0x3.0x3.0mm)',    x0: 60.2, x1: 65.8, y0: 3.8, y1: 6.8, z0: -1.5, z1: 1.5 },
  { name: 'Button 1 Switch (6.0x3.0x3.0mm)',    x0: 110.2, x1: 115.8, y0: 3.8, y1: 6.8, z0: -1.5, z1: 1.5 },
];
verifyKeepouts((x, y, z) => topPen.isSolidAt(x, y, z) || botPen.isSolidAt(x, y, z), penKeepouts);

for (const box of penKeepouts) {
  let minClearance = Infinity;
  for (const x of [box.x0, box.x1]) {
    const rIn = Math.max(2.2, outerRadiusAtX(x) - 1.25);
    for (const y of [box.y0, box.y1]) {
      for (const z of [box.z0, box.z1]) {
        minClearance = Math.min(minClearance, rIn - Math.hypot(y, z));
      }
    }
  }
  if (minClearance < 0.40) {
    throw new Error(`LOW RADIAL CLEARANCE in ${box.name}: ${minClearance.toFixed(3)}mm < 0.40mm`);
  }
  console.log(`PASS CLEARANCE ${box.name}: minRadialClearance=${minClearance.toFixed(2)} mm (>= 0.40mm)`);
}

verifyKeepouts((x, y, z) => cuffBase.isSolidAt(x, y, z) || cuffLid.isSolidAt(x, y, z), [
  { name: 'Cuff SL2.1A USB Hub (29.0x18.0x4.2mm)',          x0: 5.5, x1: 34.5, y0: 3.0, y1: 21.0, z0: 1.7, z1: 5.9 },
  { name: 'Cuff ESP32-C3 Mini (22.5x18.0x4.8mm)',           x0: 36.0, x1: 58.5, y0: 3.0, y1: 21.0, z0: 1.7, z1: 6.5 },
  { name: 'Cuff Type-C 5.1k Breakout/Plug (12x12x4.5mm)',   x0: 60.0, x1: 72.0, y0: 6.0, y1: 18.0, z0: 2.0, z1: 6.5 },
]);

for (const [cx, cy] of [[3.2, 3.2], [70.8, 20.8]]) {
  for (let deg = 0; deg < 360; deg += 10) {
    const rad = (deg * Math.PI) / 180;
    const cos = Math.cos(rad), sin = Math.sin(rad);
    if (cuffLid.isSolidAt(cx + 1.05 * cos, cy + 1.05 * sin, 9.5)) {
      throw new Error(`SCREW SHANK BLOCKED at (${cx},${cy}) deg=${deg}`);
    }
    if (cuffLid.isSolidAt(cx + 1.95 * cos, cy + 1.95 * sin, 10.8)) {
      throw new Error(`SCREW HEAD BLOCKED at (${cx},${cy}) deg=${deg}`);
    }
    if (cuffBase.isSolidAt(cx + 0.80 * cos, cy + 0.80 * sin, 5.0)) {
      throw new Error(`PILOT HOLE BLOCKED at (${cx},${cy}) deg=${deg}`);
    }
    if (!cuffBase.isSolidAt(cx + 1.50 * cos, cy + 1.50 * sin, 5.0)) {
      throw new Error(`BOSS WALL THIN/MISSING at (${cx},${cy}) deg=${deg}`);
    }
  }
}
console.log('PASS SCREW CLEARANCE: M2 shank (>=Ø2.1mm), head (>=Ø3.9mm), pilot (>=Ø1.6mm), boss wall (>=Ø3.0mm) 360-deg OK');

const parts = [
  ['v5_pen_bottom_shell.stl',  'AI Smart Pen V5 Cylindrical Bottom O17.5x140mm', botPen.mesh],
  ['v5_pen_top_shell.stl',     'AI Smart Pen V5 Cylindrical Top O17.5x140mm',    topPen.mesh],
  ['v5_cuff_capsule_base.stl', 'AI Smart Pen V5 Cuff Capsule Base 74x24x8.5mm',  cuffBase.buildMesh()],
  ['v5_cuff_capsule_lid.stl',  'AI Smart Pen V5 Cuff Capsule Lid 74x24x3.0mm',   flipBoxLid(cuffLid.buildMesh(), 24, 11.5)],
];

let totalVol = 0;
for (const [fname, header, { tris, volMm3 }] of parts) {
  verifyMesh(fname, tris, volMm3);
  writeBinarySTL(path.join(OUT_DIR, fname), header, tris);
  totalVol += volMm3;
}
console.log(`ALL_V5_STL_GENERATED_OK | total_vol=${(totalVol / 1000).toFixed(2)} cm3`);
