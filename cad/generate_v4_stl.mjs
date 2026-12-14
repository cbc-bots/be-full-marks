/**
 * Parametric Watertight Binary STL Generator for AI Smart Pen V4 (USB-C Wired Compact Edition).
 *
 * Eliminates the V3 45mm Wi-Fi antenna bay & sleeve battery pod, shrinking the pen by 33mm to
 * 102.0 x 26.0 x 21.0 mm, and fixes ALL V3 CAD collisions with automated 3D keepout checks:
 *   - XIAO ESP32S3 Sense bay: exact 21.4 x 18.2 mm inner clearance (stops placed OUTSIDE bay)
 *   - Side button backing ribs moved to bottom shell (zero clash with XIAO, camera, or display)
 *   - Narrow 0.96" IPS display pocket expanded to 34.5 x 15.0 mm with rear wire-exit notch
 *   - Dedicated rear FPC 90-deg USB-C cable exit + 470uF cap bay + optional fill-LED aperture
 *
 * Outputs (in ./cad/):
 *   1. v4_pen_bottom_shell.stl  (102.0 x 26.0 x 10.5 mm, prints flat Z=0, zero supports)
 *   2. v4_pen_top_shell.stl     (102.0 x 26.0 x 10.5 mm, flipped flat Z=0, zero supports)
 */

import fs from 'node:fs';
import path from 'node:path';

const OUT_DIR = path.resolve('cad');
fs.mkdirSync(OUT_DIR, { recursive: true });

class OrthoSolid {
  constructor() {
    this.ops = [];
  }
  add(x0, x1, y0, y1, z0, z1) {
    this.ops.push({ add: true, x0, x1, y0, y1, z0, z1 });
    return this;
  }
  cut(x0, x1, y0, y1, z0, z1) {
    this.ops.push({ add: false, x0, x1, y0, y1, z0, z1 });
    return this;
  }
  addHoleZ(cx, cy, r, z0, z1) {
    const a = r * 0.92;
    const b = r * 0.42;
    this.cut(cx - a, cx + a, cy - b, cy + b, z0, z1);
    this.cut(cx - b, cx + b, cy - a, cy + a, z0, z1);
    return this;
  }
  addBossZ(cx, cy, r, z0, z1) {
    const a = r * 0.92;
    const b = r * 0.42;
    this.add(cx - a, cx + a, cy - b, cy + b, z0, z1);
    this.add(cx - b, cx + b, cy - a, cy + a, z0, z1);
    return this;
  }

  // Exact point-in-solid query in assembled coordinates (used for automated keepout interference check)
  isSolidAt(x, y, z) {
    let solid = false;
    for (const o of this.ops) {
      if (x >= o.x0 && x <= o.x1 && y >= o.y0 && y <= o.y1 && z >= o.z0 && z <= o.z1) {
        solid = o.add;
      }
    }
    return solid;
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
      const mx = (xs[i] + xs[i + 1]) * 0.5;
      for (let j = 0; j < ny; j++) {
        const my = (ys[j] + ys[j + 1]) * 0.5;
        for (let k = 0; k < nz; k++) {
          const mz = (zs[k] + zs[k + 1]) * 0.5;
          if (this.isSolidAt(mx, my, mz)) grid[idx(i, j, k)] = 1;
        }
      }
    }

    const tris = [];
    const pushQuad = (n, v0, v1, v2, v3) => {
      tris.push([n, v0, v1, v2]);
      tris.push([n, v0, v2, v3]);
    };
    const isSolid = (i, j, k) => (i >= 0 && i < nx && j >= 0 && j < ny && k >= 0 && k < nz && grid[idx(i, j, k)] === 1);

    let volMm3 = 0;
    for (let i = 0; i < nx; i++) {
      const x0 = xs[i], x1 = xs[i + 1];
      for (let j = 0; j < ny; j++) {
        const y0 = ys[j], y1 = ys[j + 1];
        for (let k = 0; k < nz; k++) {
          if (!isSolid(i, j, k)) continue;
          const z0 = zs[k], z1 = zs[k + 1];
          volMm3 += (x1 - x0) * (y1 - y0) * (z1 - z0);
          if (!isSolid(i - 1, j, k)) pushQuad([-1, 0, 0], [x0, y0, z0], [x0, y0, z1], [x0, y1, z1], [x0, y1, z0]);
          if (!isSolid(i + 1, j, k)) pushQuad([1, 0, 0], [x1, y0, z0], [x1, y1, z0], [x1, y1, z1], [x1, y0, z1]);
          if (!isSolid(i, j - 1, k)) pushQuad([0, -1, 0], [x0, y0, z0], [x1, y0, z0], [x1, y0, z1], [x0, y0, z1]);
          if (!isSolid(i, j + 1, k)) pushQuad([0, 1, 0], [x0, y1, z0], [x0, y1, z1], [x1, y1, z1], [x1, y1, z0]);
          if (!isSolid(i, j, k - 1)) pushQuad([0, 0, -1], [x0, y0, z0], [x0, y1, z0], [x1, y1, z0], [x1, y0, z0]);
          if (!isSolid(i, j, k + 1)) pushQuad([0, 0, 1], [x0, y0, z1], [x1, y0, z1], [x1, y1, z1], [x0, y1, z1]);
        }
      }
    }
    return { tris, volMm3 };
  }
}

function flipForFlatPrint(mesh, maxY, maxZ) {
  const tx = v => [v[0], maxY - v[1], maxZ - v[2]];
  const tn = n => [n[0], -n[1], -n[2]];
  return {
    volMm3: mesh.volMm3,
    tris: mesh.tris.map(([n, a, b, c]) => [tn(n), tx(a), tx(b), tx(c)]),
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
  for (const [, a, b, c] of tris) {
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
  if (openEdges !== 0 || volMm3 <= 0) {
    throw new Error(`Mesh ${name} failed watertight check: openEdges=${openEdges}, vol=${volMm3}`);
  }
  console.log(`PASS ${name}: ${tris.length} tris | ${size.join(' x ')} mm | vol=${(volMm3 / 1000).toFixed(2)} cm3 | watertight=OK`);
}

// Automated 3D assembly keepout collision verifier (samples 0.5mm grid inside each component box)
function verifyKeepouts(bottomSolid, topSolid, boxes) {
  for (const { name, x0, x1, y0, y1, z0, z1 } of boxes) {
    for (let x = x0 + 0.1; x < x1 - 0.05; x += 0.5) {
      for (let y = y0 + 0.1; y < y1 - 0.05; y += 0.5) {
        for (let z = z0 + 0.1; z < z1 - 0.05; z += 0.5) {
          if (bottomSolid.isSolidAt(x, y, z) || topSolid.isSolidAt(x, y, z)) {
            throw new Error(`COLLISION in ${name} at (${x.toFixed(2)}, ${y.toFixed(2)}, ${z.toFixed(2)})`);
          }
        }
      }
    }
    console.log(`PASS KEEPOUT ${name}: [${x0}..${x1}] x [${y0}..${y1}] x [${z0}..${z1}] mm -> ZERO collisions`);
  }
}

// =========================================================================
// PART 1: V4 Compact Pen Bottom Shell (Paper-facing, 102 x 26.0 x 10.5 mm)
// =========================================================================
function buildPenBottomSolid() {
  const s = new OrthoSolid();
  s.add(0, 102, 0, 26.0, 0, 10.5);
  // Subtle ergonomic bottom chamfers (1.0 x 1.0 mm)
  s.cut(0, 102, 0, 1.0, 0, 1.0);
  s.cut(0, 102, 25.0, 26.0, 0, 1.0);
  // Tapered front nose strictly inside solid nose block (X=0..5.0; cavity starts at X=6.5)
  s.cut(0, 3.5, 0, 3.5, 0, 10.5);
  s.cut(0, 3.5, 22.5, 26.0, 0, 10.5);
  s.cut(3.5, 5.0, 0, 1.5, 0, 10.5);
  s.cut(3.5, 5.0, 24.5, 26.0, 0, 10.5);

  // Main internal cavity: X=6.5..100.5, Y=1.5..24.5 (23.0mm wide), Z=1.5..10.5
  s.cut(6.5, 100.5, 1.5, 24.5, 1.5, 10.5);

  // Optional Fill-LED aperture (4.0x4.0mm centered X=44.0, Y=13.0)
  s.cut(42.0, 46.0, 11.0, 15.0, 0, 1.8);

  // OV5640 AF camera retaining bay & 9.0x9.0mm lens window (centered X=54.0, Y=13.0)
  s.add(48.3, 59.7, 7.3, 18.7, 1.5, 5.5);
  s.cut(49.5, 58.5, 8.5, 17.5, 0, 6.0);

  // XIAO ESP32S3 Sense locating stops STRICTLY OUTSIDE 21.4x18.2mm inner bay (X=62.0..83.4, Y=3.9..22.1)
  s.add(60.6, 62.0, 3.9, 6.5, 1.5, 5.5);     // front-left end-stop
  s.add(60.6, 62.0, 19.5, 22.1, 1.5, 5.5);   // front-right end-stop
  s.add(64.0, 66.5, 2.7, 3.9, 1.5, 5.0);     // left rail front
  s.add(78.5, 81.0, 2.7, 3.9, 1.5, 5.0);     // left rail rear
  s.add(64.0, 66.5, 22.1, 23.3, 1.5, 5.0);   // right rail front
  s.add(78.5, 81.0, 22.1, 23.3, 1.5, 5.0);   // right rail rear
  s.add(83.4, 84.8, 3.9, 6.5, 1.5, 5.5);     // rear-left end-stop (center Y=6.5..19.5 open for USB-C!)
  s.add(83.4, 84.8, 19.5, 22.1, 1.5, 5.5);   // rear-right end-stop

  // Side Button 2 (X=35..41) & Button 1 (X=49..55) cutouts + BOTTOM-SHELL backing ribs (zero top/XIAO clash!)
  s.cut(35.0, 41.0, 24.0, 26.0, 8.0, 10.5);
  s.cut(49.0, 55.0, 24.0, 26.0, 8.0, 10.5);
  s.add(35.0, 41.0, 19.8, 21.0, 1.5, 10.3);
  s.add(49.0, 55.0, 19.8, 21.0, 1.5, 10.3);

  // Rear FPC USB-C cable strain-relief post (clear of 470uF cap X=85..96, Y=1.8..8.2 & USB-C plug Y=8.5..17.2)
  s.add(97.2, 99.4, 6.2, 8.4, 1.5, 9.5);
  // Rear tail USB-C / FPC ribbon exit window (6.0mm wide x 6.0mm total height across split)
  s.cut(99.5, 102.0, 9.0, 15.0, 7.5, 10.5);

  // 2x M2 screw bosses (front center X=9.5, Y=13.0; rear offset X=96.5, Y=20.0) with Ø1.8mm pilot hole
  s.addBossZ(9.5, 13.0, 2.6, 1.5, 10.2);
  s.addHoleZ(9.5, 13.0, 0.9, 2.2, 10.5);
  s.addBossZ(96.5, 20.0, 2.6, 1.5, 10.2);
  s.addHoleZ(96.5, 20.0, 0.9, 2.2, 10.5);

  return s;
}

// =========================================================================
// PART 2: V4 Compact Pen Top Shell (Assembled Z=10.5..21.0 -> flipped flat Z=0!)
// =========================================================================
function buildPenTopSolid() {
  const s = new OrthoSolid();
  s.add(0, 102, 0, 26.0, 10.5, 21.0);
  // Ergonomic top exterior edge chamfers
  s.cut(0, 102, 0, 1.0, 20.0, 21.0);
  s.cut(0, 102, 25.0, 26.0, 20.0, 21.0);
  // Matching tapered front nose
  s.cut(0, 3.5, 0, 3.5, 10.5, 21.0);
  s.cut(0, 3.5, 22.5, 26.0, 10.5, 21.0);
  s.cut(3.5, 5.0, 0, 1.5, 10.5, 21.0);
  s.cut(3.5, 5.0, 24.5, 26.0, 10.5, 21.0);

  // Inner cavity (wall 1.5mm -> Z=10.5..19.5)
  s.cut(6.5, 100.5, 1.5, 24.5, 10.5, 19.5);

  // Expanded Narrow 0.96" IPS Display Pocket (34.5 x 15.0 mm PCB recess + rear wire-exit notch!)
  s.add(12.6, 49.0, 4.5, 21.5, 16.5, 19.5);
  s.cut(13.5, 48.0, 5.5, 20.5, 16.0, 19.5);    // fits <=34.0 x 14.5 mm narrow PCB + solder tails
  s.cut(47.5, 49.5, 8.0, 18.0, 16.0, 19.5);    // 10mm wide rear wire-exit notch
  s.cut(18.0, 41.0, 7.25, 18.75, 19.0, 21.0);  // 23.0 x 11.5 mm viewing window (AA 21.7 x 10.8 mm)

  // Locally reinforced top wall + 0.6mm tactile aiming groove centered over OV5640 lens (X=54.0)
  s.add(51.5, 56.5, 2.5, 23.5, 19.0, 19.5);    // keeps solid 1.4mm wall beneath groove
  s.cut(53.3, 54.7, 2.5, 23.5, 20.4, 21.0);

  // Matching side Button 2 & 1 top actuator slots
  s.cut(35.0, 41.0, 24.0, 26.0, 10.5, 13.5);
  s.cut(49.0, 55.0, 24.0, 26.0, 10.5, 13.5);

  // Matching rear tail cable exit top half
  s.cut(99.5, 102.0, 9.0, 15.0, 10.5, 13.5);

  // 2x M2 countersunk screw bosses matching bottom shell (X=9.5,Y=13.0 and X=96.5,Y=20.0)
  for (const [cx, cy] of [[9.5, 13.0], [96.5, 20.0]]) {
    s.addBossZ(cx, cy, 2.8, 10.8, 19.5);
    s.addHoleZ(cx, cy, 1.15, 10.5, 21.0);
    s.addHoleZ(cx, cy, 2.1, 19.2, 21.0);
  }

  return s;
}

const bottomSolid = buildPenBottomSolid();
const topSolid = buildPenTopSolid();

// Verify ZERO 3D interference for every internal hardware module
verifyKeepouts(bottomSolid, topSolid, [
  { name: 'XIAO ESP32S3 Sense (21.0x17.8x12.0)', x0: 62.2, x1: 83.2, y0: 4.1, y1: 21.9, z0: 1.7, z1: 13.7 },
  { name: 'OV5640 AF Camera (8.5x8.5x7.0)',      x0: 49.75, x1: 58.25, y0: 8.75, y1: 17.25, z0: 0.2, z1: 7.2 },
  { name: '0.96 IPS Narrow PCB (34.0x14.5x3.0)', x0: 13.75, x1: 47.75, y0: 5.75, y1: 20.25, z0: 16.2, z1: 19.2 },
  { name: 'Button 2 Micro-Switch (6x3.2x5.0)',   x0: 35.1, x1: 40.9, y0: 21.2, y1: 24.4, z0: 8.2, z1: 13.2 },
  { name: 'Button 1 Micro-Switch (6x3.2x5.0)',   x0: 49.1, x1: 54.9, y0: 21.2, y1: 24.4, z0: 8.2, z1: 13.2 },
  { name: 'Rear FPC 90-deg USB-C Plug',          x0: 83.6, x1: 93.0, y0: 8.6, y1: 17.0, z0: 3.0, z1: 12.0 },
  { name: '470uF 10V Low-ESR Cap (11x6.3x6.3)',  x0: 85.0, x1: 96.0, y0: 1.8, y1: 8.1, z0: 1.8, z1: 8.1 },
]);

const bottomMesh = bottomSolid.buildMesh();
const topMesh = flipForFlatPrint(topSolid.buildMesh(), 26.0, 21.0);

const parts = [
  ['v4_pen_bottom_shell.stl', 'AI Smart Pen V4 Bottom Shell 102x26x10.5mm PETG', bottomMesh],
  ['v4_pen_top_shell.stl',    'AI Smart Pen V4 Top Shell 102x26x10.5mm PETG',    topMesh],
];

for (const [fname, header, { tris, volMm3 }] of parts) {
  verifyMesh(fname, tris, volMm3);
  writeBinarySTL(path.join(OUT_DIR, fname), header, tris);
}
console.log('ALL_V4_STL_GENERATED_OK');
