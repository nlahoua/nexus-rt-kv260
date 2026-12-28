// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Coupled Two-Tier 3D Digital Twin (Three.js Offline, Studio CAD Edition)
// Lower Tier: AMD/Xilinx Kria KV260 Carrier + K26C SOM + ZynqMP xck26 Silicon Die
// Upper Tier: Dynamic 64-Node Logical Topology with 3D Callouts & Raycaster Inspector
(() => {
  const Q_NAMES = ["A53→R0", "R0→A53", "A53→R1", "R1→A53", "R0→R1", "R1→R0", "R0 Pool", "R1 Pool"];
  const CPU_NAMES = ["A53-0", "A53-1", "A53-2", "A53-3", "R5F-0", "R5F-1"];
  const CPU_COLORS = ["#3b82f6", "#3b82f6", "#22d3ee", "#22d3ee", "#f59e0b", "#fb923c"];

  let state = {
    topo_state: 3, topo_name: "RING_3CORE", topo_epoch: 1, active_nodes: 16,
    hop_count: 3, rate_hz: 20000, openamp_rebuilds: 0, is_silicon: false,
    active_mask: "0xf000f000000ff", fault_mask: "0x0", visited_mask: "0x0",
    hop_trace: [0, 32, 48, 0, 0, 0, 0, 0],
    cpu_pct: [8, 6, 35, 28, 42, 36], q_hwm_pct: [0, 0, 0, 0, 0, 0, 0, 0],
    hist_bins: [], bin_ns: 2560, sweep: [], power_w: 0, temp_pl_c: 0,
    r5f0_hb: 0, r5f1_hb: 0,
  };

  let customMask = (1n << 0n) | (1n << 32n) | (1n << 35n) | (1n << 48n) | (1n << 51n);
  let explodeFactor = 1.0;
  let labelMode = "all"; // "all" | "hw" | "off"
  let camMode = "iso", autoOrbit = false;
  let camYaw = 0.50, camPitch = 0.49, camDist = 12.1;
  let targetYaw = camYaw, targetPitch = camPitch, targetDist = camDist;
  let dragging = false, lastX = 0, lastY = 0;

  // --- Formatting Helpers ---
  function fmtLat(ns) {
    const v = Number(ns || 0);
    if (v >= 1000) return `${(v / 1000).toFixed(2)} µs`;
    return `${Math.round(v)} ns`;
  }
  function fmtCount(n) {
    const v = Number(n || 0);
    if (v >= 1e6) return `${(v / 1e6).toFixed(1)}M`;
    if (v >= 1e3) return `${(v / 1e3).toFixed(1)}k`;
    return String(v);
  }

  // --- HUD Dynamic Widgets ---
  const bmGrid = document.getElementById("bitmask-grid");
  const bmBtns = [];
  for (let i = 0; i < 64; i++) {
    const b = document.createElement("button");
    b.className = "bm-bit";
    b.textContent = String(i);
    b.title = `Node ${i} (${i < 32 ? "A53" : i < 48 ? "R5F_0" : "R5F_1"})`;
    b.onclick = () => {
      const bit = 1n << BigInt(i);
      customMask ^= bit;
      if (i === 0) customMask |= 1n;
      syncBitmaskUI();
    };
    bmGrid.appendChild(b);
    bmBtns.push(b);
  }
  function syncBitmaskUI() {
    document.getElementById("mask-hex").textContent = "0x" + customMask.toString(16);
    for (let i = 0; i < 64; i++) {
      const on = (customMask & (1n << BigInt(i))) !== 0n;
      bmBtns[i].className = "bm-bit" + (on ? (i < 32 ? " on-a53" : i < 48 ? " on-r50" : " on-r51") : "");
    }
  }
  syncBitmaskUI();

  const cpuBox = document.getElementById("cpu-bars");
  CPU_NAMES.forEach((nm, i) => {
    const r = document.createElement("div");
    r.className = "core-row";
    r.innerHTML = `<span style="width:38px">${nm}</span><div class="bar-bg"><div id="cb-${i}" class="bar-fill" style="background:${CPU_COLORS[i]}"></div></div><span id="ct-${i}" style="width:34px;text-align:right">0%</span>`;
    cpuBox.appendChild(r);
  });

  const qBox = document.getElementById("q-bars");
  Q_NAMES.forEach((nm, i) => {
    const d = document.createElement("div");
    d.className = "q-item";
    d.innerHTML = `<div style="display:flex;justify-content:space-between"><span>${nm}</span><span id="qt-${i}">0%</span></div><div class="bar-bg"><div id="qb-${i}" class="bar-fill" style="background:#22d3ee"></div></div>`;
    qBox.appendChild(d);
  });

  // --- API Helpers ---
  async function postJson(url, body) {
    try {
      const r = await fetch(url, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });
      if (r.ok) applyTelemetry(await r.json());
    } catch (e) {
      document.getElementById("status-msg").textContent = "API error: " + e;
    }
  }

  document.querySelectorAll(".tbtn[data-state]").forEach((btn) => {
    btn.onclick = () => {
      const st = parseInt(btn.getAttribute("data-state"), 10);
      const nodes = parseInt(document.getElementById("sl-nodes").value, 10);
      const hops = parseInt(document.getElementById("sl-hops").value, 10);
      const mask = (st === 5) ? customMask.toString() : "0";
      postJson("/api/topo", { state: st, nodes, hops, mask, fault: 0 });
    };
  });
  document.getElementById("btn-fault").onclick = () => postJson("/api/cmd", { cmd: "FAULT mask=0x0000FFFF00000000" });
  document.getElementById("btn-clear-fault").onclick = () => postJson("/api/cmd", { cmd: "FAULT mask=0x0" });
  document.getElementById("btn-apply-mask").onclick = () => postJson("/api/cmd", { cmd: `MASK mask=0x${customMask.toString(16)}` });
  document.getElementById("btn-sweep").onclick = () => {
    document.getElementById("lbl-sweep").textContent = "RUNNING...";
    postJson("/api/sweep", {});
  };
  document.getElementById("btn-showcase").onclick = async () => {
    document.getElementById("status-msg").textContent = "Starting 36-stage live KV260 topology showcase...";
    await fetch("/api/showcase", { method: "POST", headers: { "Content-Type": "application/json" }, body: "{}" });
  };

  document.getElementById("sl-nodes").oninput = (e) => {
    document.getElementById("lbl-nodes").textContent = e.target.value;
    postJson("/api/cmd", { cmd: `CFG nodes=${e.target.value}` });
  };
  document.getElementById("sl-hops").oninput = (e) => {
    document.getElementById("lbl-hops").textContent = e.target.value;
    postJson("/api/cmd", { cmd: `CFG hops=${e.target.value}` });
  };
  document.getElementById("sl-rate").oninput = (e) => {
    const khz = Math.round(parseInt(e.target.value, 10) / 1000);
    document.getElementById("lbl-rate").textContent = `${khz} kHz`;
    postJson("/api/cmd", { cmd: `CFG rate=${e.target.value}` });
  };
  document.getElementById("sl-explode").oninput = (e) => {
    explodeFactor = parseFloat(e.target.value);
    document.getElementById("lbl-explode").textContent = `${Math.round(explodeFactor * 100)}%`;
    rebuildLogicalLayer();
  };

  document.getElementById("btn-labels").onclick = () => {
    labelMode = labelMode === "all" ? "hw" : labelMode === "hw" ? "off" : "all";
    const btn = document.getElementById("btn-labels");
    btn.textContent = `Labels: ${labelMode.toUpperCase()}`;
    btn.classList.toggle("is-off", labelMode === "off");
  };
  document.getElementById("btn-panels").onclick = () => {
    document.body.classList.toggle("panels-hidden");
  };

  document.querySelectorAll(".cbtn[data-cam]").forEach((btn) => {
    btn.onclick = () => {
      document.querySelectorAll(".cbtn").forEach((x) => x.classList.remove("active"));
      btn.classList.add("active");
      camMode = btn.getAttribute("data-cam");
      autoOrbit = (camMode === "orbit");
      if (camMode === "iso")  { targetYaw = 0.50;  targetPitch = 0.49; targetDist = 12.1; }
      if (camMode === "die")  { targetYaw = 0.00;  targetPitch = 1.24; targetDist = 7.4; }
      if (camMode === "topo") { targetYaw = 0.12;  targetPitch = 1.05; targetDist = 8.4; }
      if (camMode === "axi")  { targetYaw = -0.32; targetPitch = 0.30; targetDist = 6.2; }
    };
  });

  // --- Procedural Canvas Textures (100% offline PBR & silkscreen) ---
  function makePcbTexture() {
    const cv = document.createElement("canvas");
    cv.width = 1024; cv.height = 680;
    const ctx = cv.getContext("2d");
    // Dark teal-slate FR-4 solder mask
    const g = ctx.createLinearGradient(0, 0, cv.width, cv.height);
    g.addColorStop(0, "#0b2429");
    g.addColorStop(0.5, "#0d2a2f");
    g.addColorStop(1, "#081c22");
    ctx.fillStyle = g;
    ctx.fillRect(0, 0, cv.width, cv.height);

    // Subtle fiberglass weave grid
    ctx.strokeStyle = "rgba(45, 212, 191, 0.045)";
    ctx.lineWidth = 1;
    for (let x = 0; x < cv.width; x += 16) { ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, cv.height); ctx.stroke(); }
    for (let y = 0; y < cv.height; y += 16) { ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(cv.width, y); ctx.stroke(); }

    // Copper PCB traces & differential pairs
    ctx.strokeStyle = "rgba(22, 163, 148, 0.24)";
    ctx.lineWidth = 2;
    for (let i = 0; i < 28; i++) {
      const y0 = 60 + i * 20;
      ctx.beginPath();
      ctx.moveTo(28, y0);
      ctx.lineTo(140 + (i % 5) * 18, y0);
      ctx.lineTo(185 + (i % 5) * 18, y0 + ((i % 2) ? 26 : -26));
      ctx.lineTo(310, y0 + ((i % 2) ? 26 : -26));
      ctx.stroke();
    }
    for (let i = 0; i < 18; i++) {
      const x0 = 680 + i * 16;
      ctx.beginPath();
      ctx.moveTo(x0, 560);
      ctx.lineTo(x0, 640);
      ctx.stroke();
    }
    // Gold-rimmed via rings
    for (let i = 0; i < 65; i++) {
      const vx = 40 + ((i * 157) % 944);
      const vy = 40 + ((i * 223) % 600);
      ctx.fillStyle = "rgba(217, 177, 74, 0.45)";
      ctx.beginPath(); ctx.arc(vx, vy, 3.2, 0, Math.PI * 2); ctx.fill();
      ctx.fillStyle = "#040810";
      ctx.beginPath(); ctx.arc(vx, vy, 1.4, 0, Math.PI * 2); ctx.fill();
    }
    // Outer white silkscreen border
    ctx.strokeStyle = "rgba(226, 232, 240, 0.42)";
    ctx.lineWidth = 2.5;
    ctx.strokeRect(18, 18, cv.width - 36, cv.height - 36);

    // Crisp Carrier Silkscreen Markings
    ctx.fillStyle = "rgba(241, 245, 249, 0.78)";
    ctx.font = "bold 20px monospace";
    ctx.fillText("AMD / XILINX  KRIA KV260", 42, 642);
    ctx.font = "600 13px monospace";
    ctx.fillStyle = "rgba(148, 224, 235, 0.72)";
    ctx.fillText("VISION AI CARRIER · K26C SOM · xck26-sfvc784-2LV-c", 350, 642);
    ctx.fillStyle = "rgba(241, 245, 249, 0.58)";
    ctx.font = "bold 12px monospace";
    ctx.fillText("GbE RJ45", 130, 44);
    ctx.fillText("HDMI", 278, 44);
    ctx.fillText("DP", 362, 44);
    ctx.fillText("USB 3.0 ×2", 435, 44);
    ctx.fillText("12V DC", 585, 44);
    ctx.fillText("PMOD", 910, 608);
    ctx.fillText("JTAG / µSD", 42, 598);

    const tex = new THREE.CanvasTexture(cv);
    tex.anisotropy = 4;
    return tex;
  }

  function makeDieBlockTexture(title, sub, accentHex, gridN = 4) {
    const cv = document.createElement("canvas");
    cv.width = 512; cv.height = 320;
    const ctx = cv.getContext("2d");
    ctx.fillStyle = "#0b1424";
    ctx.fillRect(0, 0, cv.width, cv.height);

    // Silicon cell array pattern
    ctx.strokeStyle = accentHex + "2e";
    ctx.lineWidth = 1.5;
    for (let i = 1; i < gridN; i++) {
      const gx = (cv.width / gridN) * i;
      const gy = (cv.height / Math.max(2, gridN - 1)) * i;
      ctx.beginPath(); ctx.moveTo(gx, 16); ctx.lineTo(gx, cv.height - 16); ctx.stroke();
      if (gy < cv.height - 16) { ctx.beginPath(); ctx.moveTo(16, gy); ctx.lineTo(cv.width - 16, gy); ctx.stroke(); }
    }
    // Outer metallic bezel
    ctx.strokeStyle = accentHex + "bb";
    ctx.lineWidth = 6;
    ctx.strokeRect(8, 8, cv.width - 16, cv.height - 16);
    // Corner fiducial ticks
    ctx.fillStyle = accentHex;
    ctx.fillRect(14, 14, 24, 6);
    ctx.fillRect(cv.width - 38, cv.height - 20, 24, 6);

    // Crisp silkscreen text
    ctx.textAlign = "center";
    ctx.fillStyle = "#f8fafc";
    ctx.font = "bold 46px 'Segoe UI', system-ui, sans-serif";
    ctx.fillText(title, cv.width / 2, 148);
    ctx.fillStyle = accentHex;
    ctx.font = "700 28px ui-monospace, Consolas, monospace";
    ctx.fillText(sub, cv.width / 2, 198);

    const tex = new THREE.CanvasTexture(cv);
    tex.anisotropy = 4;
    return tex;
  }

  function makeGlowTexture(hex) {
    const cv = document.createElement("canvas");
    cv.width = 64; cv.height = 64;
    const ctx = cv.getContext("2d");
    const g = ctx.createRadialGradient(32, 32, 2, 32, 32, 30);
    g.addColorStop(0, "#ffffff");
    g.addColorStop(0.28, hex);
    g.addColorStop(1, "rgba(0,0,0,0)");
    ctx.fillStyle = g;
    ctx.fillRect(0, 0, 64, 64);
    return new THREE.CanvasTexture(cv);
  }

  function makeDieFloorTexture() {
    const cv = document.createElement("canvas");
    cv.width = 1024; cv.height = 640;
    const ctx = cv.getContext("2d");
    ctx.fillStyle = "#0e192b";
    ctx.fillRect(0, 0, cv.width, cv.height);
    // Micro-lithography pattern
    ctx.strokeStyle = "rgba(148, 163, 184, 0.08)";
    ctx.lineWidth = 1;
    for (let x = 0; x < cv.width; x += 24) { ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, cv.height); ctx.stroke(); }
    for (let y = 0; y < cv.height; y += 24) { ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(cv.width, y); ctx.stroke(); }
    // Subtle PS/PL partition labels on substrate
    ctx.fillStyle = "rgba(56, 189, 248, 0.25)";
    ctx.font = "bold 20px monospace";
    ctx.fillText("PS — PROCESSING SYSTEM (ARM APU + RPU)", 30, 34);
    ctx.fillStyle = "rgba(167, 139, 250, 0.28)";
    ctx.fillText("PL — PROGRAMMABLE LOGIC (200 MHz FPGA FABRIC)", 30, 616);
    const tex = new THREE.CanvasTexture(cv);
    tex.anisotropy = 4;
    return tex;
  }

  // --- Three.js Scene Setup ---
  const scene = new THREE.Scene();
  scene.background = new THREE.Color(0x050a14);
  scene.fog = new THREE.FogExp2(0x050a14, 0.026);

  const camera = new THREE.PerspectiveCamera(38, window.innerWidth / window.innerHeight, 0.1, 100);
  const renderer = new THREE.WebGLRenderer({ antialias: true, powerPreference: "high-performance" });
  renderer.setSize(window.innerWidth, window.innerHeight);
  renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
  renderer.shadowMap.enabled = true;
  renderer.shadowMap.type = THREE.PCFSoftShadowMap;
  renderer.toneMapping = THREE.ACESFilmicToneMapping;
  renderer.toneMappingExposure = 1.18;
  document.getElementById("viewport").appendChild(renderer.domElement);

  // Studio 3-point lighting
  scene.add(new THREE.HemisphereLight(0xc2e2ff, 0x0b1220, 0.85));
  const key = new THREE.DirectionalLight(0xffffff, 1.35);
  key.position.set(-6, 13, 8);
  key.castShadow = true;
  key.shadow.mapSize.set(2048, 2048);
  key.shadow.camera.near = 2; key.shadow.camera.far = 30;
  key.shadow.camera.left = -7; key.shadow.camera.right = 7;
  key.shadow.camera.top = 7; key.shadow.camera.bottom = -7;
  key.shadow.bias = -0.0005;
  scene.add(key);
  const rim = new THREE.DirectionalLight(0x22d3ee, 0.72);
  rim.position.set(8, 5, -7);
  scene.add(rim);
  const warmFill = new THREE.DirectionalLight(0xf59e0b, 0.35);
  warmFill.position.set(7, 3, 6);
  scene.add(warmFill);

  // Subtle Studio Floor & Blueprint Grid
  const floor = new THREE.Mesh(
    new THREE.PlaneGeometry(40, 40),
    new THREE.MeshStandardMaterial({ color: 0x050a14, roughness: 0.92, metalness: 0.1 })
  );
  floor.rotation.x = -Math.PI / 2;
  floor.position.y = -0.64;
  floor.receiveShadow = true;
  scene.add(floor);
  const grid = new THREE.GridHelper(22, 32, 0x1e3a5f, 0x0d1b30);
  grid.position.y = -0.63;
  scene.add(grid);

  // --- 3D HTML Callout Label Manager ---
  const labelsLayer = document.getElementById("labels-layer");
  const callouts = []; // { el, titleEl, subEl, pos: Vector3, group: "hw"|"logic", yOffset }

  function addCallout(title, sub, x, y, z, accent, group = "hw", opts = {}) {
    const el = document.createElement("div");
    el.className = "callout-3d" + (opts.hero ? " is-hero" : "");
    el.style.setProperty("--accent", accent);
    const card = document.createElement("div");
    card.className = "callout-card";
    const tEl = document.createElement("div");
    tEl.className = "callout-title";
    tEl.textContent = title;
    const sEl = document.createElement("div");
    sEl.className = "callout-sub";
    sEl.textContent = sub;
    card.appendChild(tEl);
    card.appendChild(sEl);
    const stem = document.createElement("div");
    stem.className = "callout-stem";
    if (opts.stemH) stem.style.height = `${opts.stemH}px`;
    const dot = document.createElement("div");
    dot.className = "callout-dot";
    el.appendChild(card);
    el.appendChild(stem);
    el.appendChild(dot);
    labelsLayer.appendChild(el);
    const item = { el, titleEl: tEl, subEl: sEl, pos: new THREE.Vector3(x, y, z), group, id: opts.id || "" };
    callouts.push(item);
    return item;
  }

  function clearLogicCallouts() {
    for (let i = callouts.length - 1; i >= 0; i--) {
      if (callouts[i].group === "logic") {
        callouts[i].el.remove();
        callouts.splice(i, 1);
      }
    }
  }

  // --- Raycastable Hardware Registry ---
  const pickables = [];

  function addBox(grp, w, h, d, x, y, z, col, emissive = 0x000000, metal = 0.4, rough = 0.42, opacity = 1.0, info = null) {
    const mat = new THREE.MeshStandardMaterial({
      color: col, emissive, emissiveIntensity: emissive ? 0.28 : 0.0,
      metalness: metal, roughness: rough, transparent: opacity < 1.0, opacity,
    });
    const m = new THREE.Mesh(new THREE.BoxGeometry(w, h, d), mat);
    m.position.set(x, y, z);
    m.castShadow = opacity > 0.9;
    m.receiveShadow = true;
    if (info) { m.userData.info = info; pickables.push(m); }
    grp.add(m);
    return m;
  }

  function addChipModule(grp, w, h, d, x, y, z, bodyCol, accentHex, title, sub, info, gridN = 4, addPins = true) {
    const g = new THREE.Group();
    g.position.set(x, y, z);

    // Dark anodized base collar / package substrate
    const collar = new THREE.Mesh(
      new THREE.BoxGeometry(w + 0.06, 0.035, d + 0.06),
      new THREE.MeshStandardMaterial({ color: 0x1e293b, metalness: 0.72, roughness: 0.35 })
    );
    collar.position.y = -h / 2 + 0.015;
    collar.castShadow = true; collar.receiveShadow = true;
    g.add(collar);

    // Chamfered silicon core
    const core = new THREE.Mesh(
      new THREE.BoxGeometry(w, h, d),
      new THREE.MeshStandardMaterial({ color: bodyCol, metalness: 0.55, roughness: 0.32 })
    );
    core.castShadow = true; core.receiveShadow = true;
    core.userData.info = info;
    pickables.push(core);
    g.add(core);

    // Sharp wireframe edge trim
    const edges = new THREE.LineSegments(
      new THREE.EdgesGeometry(new THREE.BoxGeometry(w + 0.004, h + 0.004, d + 0.004)),
      new THREE.LineBasicMaterial({ color: accentHex, transparent: true, opacity: 0.78 })
    );
    g.add(edges);

    // Silkscreen decal plate on top
    const decal = new THREE.Mesh(
      new THREE.PlaneGeometry(w * 0.94, d * 0.90),
      new THREE.MeshBasicMaterial({ map: makeDieBlockTexture(title, sub, accentHex, gridN), transparent: false })
    );
    decal.rotation.x = -Math.PI / 2;
    decal.position.y = h / 2 + 0.003;
    g.add(decal);

    // Metallic perimeter micro-pins
    if (addPins) {
      const pinMat = new THREE.MeshStandardMaterial({ color: 0xd4b14a, metalness: 0.9, roughness: 0.22 });
      const pinGeo = new THREE.BoxGeometry(0.025, 0.018, 0.045);
      const count = Math.max(4, Math.floor(w / 0.14));
      for (let i = 0; i < count; i++) {
        const px = -w * 0.44 + (i / (count - 1)) * w * 0.88;
        const p1 = new THREE.Mesh(pinGeo, pinMat);
        p1.position.set(px, -h / 2 + 0.009, d / 2 + 0.032);
        const p2 = new THREE.Mesh(pinGeo, pinMat);
        p2.position.set(px, -h / 2 + 0.009, -d / 2 - 0.032);
        g.add(p1, p2);
      }
    }

    grp.add(g);
    return { group: g, core, edges };
  }

  // --- LOWER TIER: AUTHENTIC MULTI-PART KRIA KV260 ASSEMBLY ---
  const physGroup = new THREE.Group();
  scene.add(physGroup);

  // 1. KV260 Carrier PCB with procedural FR-4 texture & silkscreen
  const carrierMat = [
    new THREE.MeshStandardMaterial({ color: 0x0f2e32, metalness: 0.35, roughness: 0.5 }),
    new THREE.MeshStandardMaterial({ color: 0x0f2e32, metalness: 0.35, roughness: 0.5 }),
    new THREE.MeshStandardMaterial({ map: makePcbTexture(), metalness: 0.25, roughness: 0.48 }),
    new THREE.MeshStandardMaterial({ color: 0x061619, metalness: 0.2, roughness: 0.7 }),
    new THREE.MeshStandardMaterial({ color: 0x0f2e32, metalness: 0.35, roughness: 0.5 }),
    new THREE.MeshStandardMaterial({ color: 0x0f2e32, metalness: 0.35, roughness: 0.5 }),
  ];
  const carrier = new THREE.Mesh(new THREE.BoxGeometry(7.6, 0.13, 5.0), carrierMat);
  carrier.position.set(0, -0.52, 0);
  carrier.receiveShadow = true; carrier.castShadow = true;
  carrier.userData.info = { name: "Kria KV260 Vision AI Carrier", meta: "FR-4 Carrier PCB · GbE · HDMI · DP · USB3 · PMOD · 12V" };
  pickables.push(carrier);
  physGroup.add(carrier);

  // 4 Brushed-brass corner standoffs & hex screws
  const brassMat = new THREE.MeshStandardMaterial({ color: 0xcfa94a, metalness: 0.88, roughness: 0.24 });
  const steelMat = new THREE.MeshStandardMaterial({ color: 0x94a3b8, metalness: 0.90, roughness: 0.26 });
  [[-3.52, -2.22], [3.52, -2.22], [-3.52, 2.22], [3.52, 2.22]].forEach(([sx, sz]) => {
    const post = new THREE.Mesh(new THREE.CylinderGeometry(0.11, 0.11, 0.20, 6), brassMat);
    post.position.set(sx, -0.49, sz);
    const screw = new THREE.Mesh(new THREE.CylinderGeometry(0.08, 0.08, 0.04, 16), steelMat);
    screw.position.set(sx, -0.37, sz);
    physGroup.add(post, screw);
  });

  // Rear I/O metallic connector cluster (North edge Z = -2.22)
  const cageMat = new THREE.MeshStandardMaterial({ color: 0x7a8899, metalness: 0.88, roughness: 0.28 });
  const darkPortMat = new THREE.MeshStandardMaterial({ color: 0x0a0f18, metalness: 0.2, roughness: 0.7 });
  // RJ45 Gigabit Ethernet + green/amber LEDs
  const rj45 = addBox(physGroup, 0.62, 0.42, 0.56, -2.42, -0.24, -2.18, 0x8a97a6, 0, 0.88, 0.25, 1.0,
    { name: "RJ45 Gigabit Ethernet", meta: "Realtek USB-GbE Link · 192.168.137.2" });
  addBox(physGroup, 0.42, 0.24, 0.04, -2.42, -0.24, -2.46, 0x050911, 0, 0.2, 0.8);
  const ethLedG = addBox(physGroup, 0.06, 0.04, 0.05, -2.62, -0.05, -2.45, 0x10b981, 0x10b981, 0.2, 0.3);
  const ethLedA = addBox(physGroup, 0.06, 0.04, 0.05, -2.22, -0.05, -2.45, 0xf59e0b, 0xf59e0b, 0.2, 0.3);
  // HDMI & DisplayPort
  addBox(physGroup, 0.54, 0.22, 0.42, -1.55, -0.34, -2.22, 0x9aa6b4, 0, 0.9, 0.22, 1.0,
    { name: "HDMI 1.4 Output", meta: "Native 1920×1080 · Arm Mali-400 MP2 DRM/KMS" });
  addBox(physGroup, 0.50, 0.24, 0.44, -0.82, -0.33, -2.21, 0x8896a6, 0, 0.88, 0.24, 1.0,
    { name: "DisplayPort 1.2", meta: "ZynqMP DP Subsystem · 4K capable" });
  // Stacked Dual USB 3.0 cage
  addBox(physGroup, 0.56, 0.46, 0.52, -0.02, -0.22, -2.18, 0x8f9dad, 0, 0.9, 0.24, 1.0,
    { name: "Dual USB 3.0 Host", meta: "xHCI SuperSpeed 5 Gbps" });
  addBox(physGroup, 0.42, 0.08, 0.05, -0.02, -0.14, -2.44, 0x0284c7, 0x0284c7, 0.2, 0.4);
  addBox(physGroup, 0.42, 0.08, 0.05, -0.02, -0.30, -2.44, 0x0284c7, 0x0284c7, 0.2, 0.4);
  // 12V DC Barrel Jack
  const dcBody = addBox(physGroup, 0.40, 0.34, 0.44, 0.88, -0.28, -2.20, 0x111827, 0, 0.3, 0.55, 1.0,
    { name: "12V DC Power Input", meta: "INA260 Rail Sensor · Live W Telemetry" });
  const dcHole = new THREE.Mesh(new THREE.CylinderGeometry(0.11, 0.11, 0.06, 16), darkPortMat);
  dcHole.rotation.x = Math.PI / 2; dcHole.position.set(0.88, -0.28, -2.42);
  physGroup.add(dcHole);
  // PMOD 12-pin header (bottom-right)
  addBox(physGroup, 0.86, 0.16, 0.24, 2.95, -0.37, 2.02, 0x0f172a, 0, 0.25, 0.65, 1.0,
    { name: "12-Pin PMOD Header", meta: "PL 3.3V Digital I/O" });
  for (let i = 0; i < 6; i++) {
    const px = 2.62 + i * 0.13;
    addBox(physGroup, 0.025, 0.16, 0.025, px, -0.26, 1.96, 0xd4b14a, 0, 0.92, 0.2);
    addBox(physGroup, 0.025, 0.16, 0.025, px, -0.26, 2.08, 0xd4b14a, 0, 0.92, 0.2);
  }
  // microSD slot (left-south)
  addBox(physGroup, 0.58, 0.09, 0.54, -3.12, -0.41, 1.72, 0x94a3b8, 0, 0.88, 0.25, 1.0,
    { name: "microSD Card Slot", meta: "Ubuntu 24.04 · 6.8.0-1036-xilinx" });
  // Status LED strip on front-left carrier
  const pwrLed = addBox(physGroup, 0.10, 0.05, 0.07, -2.55, -0.43, 2.15, 0x10b981, 0x10b981, 0.1, 0.25);
  const doneLed = addBox(physGroup, 0.10, 0.05, 0.07, -2.35, -0.43, 2.15, 0x22d3ee, 0x22d3ee, 0.1, 0.25);

  // 2. K26C SOM PCB elevated on gold mezzanine connectors
  const somPcb = addBox(physGroup, 5.75, 0.11, 3.55, 0, -0.32, 0.05, 0x0b1220, 0, 0.55, 0.38, 1.0,
    { name: "Kria K26C SOM", meta: "System-on-Module · 4 GB DDR4 · eMMC · xck26 MPSoC" });
  physGroup.add(new THREE.LineSegments(
    new THREE.EdgesGeometry(new THREE.BoxGeometry(5.76, 0.12, 3.56)),
    new THREE.LineBasicMaterial({ color: 0x38bdf8, transparent: true, opacity: 0.38 })
  ).translateY(-0.32).translateZ(0.05));
  // Dual gold mezzanine connector rails under SOM
  addBox(physGroup, 3.6, 0.08, 0.14, 0, -0.41, -1.35, 0xcfa94a, 0, 0.88, 0.25);
  addBox(physGroup, 3.6, 0.08, 0.14, 0, -0.41,  1.45, 0xcfa94a, 0, 0.88, 0.25);

  // 4x LPDDR4/DDR4 memory IC packages flanking the xck26 die
  [-2.58, 2.58].forEach((dx) => {
    [-0.65, 0.65].forEach((dz) => {
      addBox(physGroup, 0.42, 0.09, 0.92, dx, -0.22, dz, 0x161f30, 0, 0.3, 0.55, 1.0,
        { name: "DDR4 DRAM (4 GB Total)", meta: "64-bit PS Memory Controller · 2400 MT/s" });
    });
  });

  // 3. ZynqMP xck26 Silicon Interposer / Die Substrate
  const dieMat = [
    new THREE.MeshStandardMaterial({ color: 0x1e293b, metalness: 0.72, roughness: 0.3 }),
    new THREE.MeshStandardMaterial({ color: 0x1e293b, metalness: 0.72, roughness: 0.3 }),
    new THREE.MeshStandardMaterial({ map: makeDieFloorTexture(), metalness: 0.6, roughness: 0.32 }),
    new THREE.MeshStandardMaterial({ color: 0x0b1220, metalness: 0.5, roughness: 0.5 }),
    new THREE.MeshStandardMaterial({ color: 0x1e293b, metalness: 0.72, roughness: 0.3 }),
    new THREE.MeshStandardMaterial({ color: 0x1e293b, metalness: 0.72, roughness: 0.3 }),
  ];
  const dieMesh = new THREE.Mesh(new THREE.BoxGeometry(4.56, 0.10, 2.90), dieMat);
  dieMesh.position.set(0, -0.21, 0.02);
  dieMesh.castShadow = true; dieMesh.receiveShadow = true;
  dieMesh.userData.info = { name: "AMD ZynqMP xck26 Die", meta: "117k LUTs · 234k FFs · 144 BRAM · 4×A53 + 2×R5F" };
  pickables.push(dieMesh);
  physGroup.add(dieMesh);

  // Gold BGA perimeter frame around xck26 interposer
  const bgaEdge = new THREE.LineSegments(
    new THREE.EdgesGeometry(new THREE.BoxGeometry(4.58, 0.105, 2.92)),
    new THREE.LineBasicMaterial({ color: 0xfbbf24, transparent: true, opacity: 0.45 })
  );
  bgaEdge.position.set(0, -0.21, 0.02);
  physGroup.add(bgaEdge);

  // --- SILICON SUB-BLOCKS (PS North / PL South) ---
  const blockPos = {
    a53_01: [-1.42, -0.05, -0.76],
    a53_23: [-0.42, -0.05, -0.76],
    l2_cci: [-0.92, -0.08, -0.24],
    r5f_0:  [ 0.62, -0.05, -0.76],
    r5f_1:  [ 1.62, -0.05, -0.76],
    ocm:    [ 1.12, -0.07, -0.24],
    prof:   [-0.95, -0.04,  0.76],
    bram0:  [ 0.62, -0.04,  0.76],
    bram1:  [ 1.62, -0.04,  0.76],
  };

  addChipModule(physGroup, 0.88, 0.20, 0.62, ...blockPos.a53_01, 0x162b4d, "#3b82f6",
    "A53 0–1", "Linux + UI", { name: "Cortex-A53 Cores 0–1", meta: "1.33 GHz · Ubuntu 24.04 · WebGL + Mali-400 UI" }, 4);
  addChipModule(physGroup, 0.88, 0.20, 0.62, ...blockPos.a53_23, 0x0d3345, "#22d3ee",
    "A53 2–3", "RT Isolated", { name: "Cortex-A53 Cores 2–3", meta: "1.33 GHz · SCHED_FIFO · OpenAMP Gateway" }, 4);
  addChipModule(physGroup, 1.88, 0.13, 0.30, ...blockPos.l2_cci, 0x1e293b, "#94a3b8",
    "CCI-400", "1 MB L2 Cache", { name: "CCI-400 + L2 Cache", meta: "Coherent Interconnect for APU Cluster" }, 6, false);

  const r50Mod = addChipModule(physGroup, 0.88, 0.20, 0.62, ...blockPos.r5f_0, 0x3b2408, "#f59e0b",
    "R5F_0", "TCM · 381 MHz", { name: "Cortex-R5F_0 (Split)", meta: "380.9 MHz · 64K ATCM / 64K BTCM · Nodes 32..47" }, 4);
  const r51Mod = addChipModule(physGroup, 0.88, 0.20, 0.62, ...blockPos.r5f_1, 0x3f1d0a, "#fb923c",
    "R5F_1", "TCM · 381 MHz", { name: "Cortex-R5F_1 (Split)", meta: "380.9 MHz · 64K ATCM / 64K BTCM · Nodes 48..63" }, 4);
  addChipModule(physGroup, 1.88, 0.14, 0.30, ...blockPos.ocm, 0x0a2e2c, "#14b8a6",
    "OCM LINK 2", "0xFFFE0000 · 32K", { name: "Non-Secure OCM Link 2", meta: "0xFFFE_0000 · 32 KiB · Inter-R5 OpenAMP Vring" }, 6, false);

  // Gold PS-PL AXI Bridge bar with 16 vertical metallic bus pins
  const axiBar = addBox(physGroup, 4.30, 0.06, 0.16, 0, -0.11, 0.16, 0xd9a838, 0xb45309, 0.92, 0.22, 1.0,
    { name: "PS-PL AXI-Lite Bridge", meta: "M_AXI_HPM0_FPD (32b) + M_AXI_HPM0_LPD (32b)" });
  for (let i = 0; i < 16; i++) {
    const bx = -1.98 + (i / 15) * 3.96;
    const pin = new THREE.Mesh(
      new THREE.CylinderGeometry(0.018, 0.018, 0.14, 8),
      new THREE.MeshStandardMaterial({ color: 0xfde68a, metalness: 0.95, roughness: 0.18 })
    );
    pin.position.set(bx, -0.05, 0.16);
    physGroup.add(pin);
  }

  // PL 200 MHz AXI-Lite Profiler with 200 MHz oscillator canister + histogram tile block
  addChipModule(physGroup, 1.98, 0.22, 0.86, ...blockPos.prof, 0x24124a, "#a78bfa",
    "PL PROFILER", "0xA0010000 · 200 MHz", { name: "200 MHz AXI-Lite Profiler", meta: "0xA001_0000 · 5 ns Tick · 4 Hist + 8 Q + 6 IRQ" }, 6);
  // Metallic 200 MHz clock oscillator canister next to profiler
  const osc = new THREE.Mesh(
    new THREE.CylinderGeometry(0.11, 0.11, 0.14, 20),
    new THREE.MeshStandardMaterial({ color: 0xcbd5e1, metalness: 0.92, roughness: 0.2 })
  );
  osc.position.set(-2.05, -0.09, 0.76);
  osc.userData.info = { name: "clk_pl_0 Oscillator", meta: "200.000 MHz (5.000 ns) · WNS = +0.138 ns" };
  pickables.push(osc);
  physGroup.add(osc);
  // Micro RAM64M8 histogram bank strip inside PL region
  addBox(physGroup, 0.56, 0.05, 0.14, -1.58, 0.09, 1.07, 0x6d28d9, 0x8b5cf6, 0.5, 0.3, 1.0,
    { name: "LUTRAM64 Histograms", meta: "40 × RAM64M8 · 4 × 64-bin RTT Engines" });

  // BRAM_CH0 & BRAM_CH1 with 8 stacked RAMB36E2 memory slices (16 tiles total)
  addChipModule(physGroup, 0.88, 0.20, 0.86, ...blockPos.bram0, 0x0c2c4a, "#38bdf8",
    "BRAM_CH0", "0xA0040000 · 32K", { name: "OpenAMP Link 0 (BRAM_CH0)", meta: "0xA004_0000 / 0x8001_0000 · 8× RAMB36E2" }, 4);
  addChipModule(physGroup, 0.88, 0.20, 0.86, ...blockPos.bram1, 0x3b1f0b, "#fb923c",
    "BRAM_CH1", "0xA0050000 · 32K", { name: "OpenAMP Link 1 (BRAM_CH1)", meta: "0xA005_0000 / 0x8002_0000 · 8× RAMB36E2" }, 4);
  for (let s = 0; s < 4; s++) {
    addBox(physGroup, 0.14, 0.06, 0.10, 0.38 + s * 0.16, 0.09, 1.11, 0x0ea5e9, 0x0284c7, 0.6, 0.3);
    addBox(physGroup, 0.14, 0.06, 0.10, 1.38 + s * 0.16, 0.09, 1.11, 0xf97316, 0xea580c, 0.6, 0.3);
  }

  // Dynamic 3D CPU utilization pillars with glowing cap
  const cpuPillars = [
    [-1.64, -0.96, 0x3b82f6], [-1.20, -0.96, 0x3b82f6],
    [-0.64, -0.96, 0x22d3ee], [-0.20, -0.96, 0x22d3ee],
    [ 0.62, -0.96, 0xf59e0b], [ 1.62, -0.96, 0xfb923c],
  ].map(([x, z, col], idx) => {
    const m = addBox(physGroup, 0.13, 0.12, 0.13, x, 0.14, z, col, col, 0.35, 0.25, 0.92,
      { name: `CPU ${CPU_NAMES[idx]}`, meta: "Live hardware utilization pillar" });
    return m;
  });

  // Dynamic 3D Queue HWM bars along PL Profiler front edge
  const qBars3D = [];
  for (let q = 0; q < 8; q++) {
    qBars3D.push(addBox(physGroup, 0.11, 0.08, 0.11, -1.68 + q * 0.21, 0.13, 0.44, 0x38bdf8, 0x0ea5e9, 0.3, 0.25, 0.95,
      { name: `Queue ${Q_NAMES[q]}`, meta: "32-slot OpenAMP vring HWM tracker" }));
  }

  // Fault beacon + pulsing X-cross hazard on R5F_0
  const r50FaultRing = new THREE.Mesh(
    new THREE.TorusGeometry(0.56, 0.028, 12, 40),
    new THREE.MeshBasicMaterial({ color: 0xf43f5e, transparent: true, opacity: 0.0 })
  );
  r50FaultRing.rotation.x = Math.PI / 2;
  r50FaultRing.position.set(0.62, 0.12, -0.76);
  physGroup.add(r50FaultRing);
  const r50FaultX = new THREE.Group();
  r50FaultX.position.set(0.62, 0.22, -0.76);
  const xMat = new THREE.MeshBasicMaterial({ color: 0xf43f5e, transparent: true, opacity: 0.95 });
  const xb1 = new THREE.Mesh(new THREE.BoxGeometry(0.76, 0.04, 0.08), xMat); xb1.rotation.y = Math.PI / 4;
  const xb2 = new THREE.Mesh(new THREE.BoxGeometry(0.76, 0.04, 0.08), xMat); xb2.rotation.y = -Math.PI / 4;
  r50FaultX.add(xb1, xb2); r50FaultX.visible = false;
  physGroup.add(r50FaultX);

  const r51FaultRing = new THREE.Mesh(
    new THREE.TorusGeometry(0.56, 0.028, 12, 40),
    new THREE.MeshBasicMaterial({ color: 0xf43f5e, transparent: true, opacity: 0.0 })
  );
  r51FaultRing.rotation.x = Math.PI / 2;
  r51FaultRing.position.set(1.62, 0.12, -0.76);
  physGroup.add(r51FaultRing);
  const r51FaultX = new THREE.Group();
  r51FaultX.position.set(1.62, 0.22, -0.76);
  const x1b1 = new THREE.Mesh(new THREE.BoxGeometry(0.76, 0.04, 0.08), xMat); x1b1.rotation.y = Math.PI / 4;
  const x1b2 = new THREE.Mesh(new THREE.BoxGeometry(0.76, 0.04, 0.08), xMat); x1b2.rotation.y = -Math.PI / 4;
  r51FaultX.add(x1b1, x1b2); r51FaultX.visible = false;
  physGroup.add(r51FaultX);

  // 3 Glass-Jacketed Persistent OpenAMP Vring Conduits with metallic ferrules
  function makeConduit(p0, p1, h, hex, name, meta) {
    const mid = new THREE.Vector3((p0[0] + p1[0]) / 2, Math.max(p0[1], p1[1]) + h, (p0[2] + p1[2]) / 2);
    const curve = new THREE.QuadraticBezierCurve3(new THREE.Vector3(...p0), mid, new THREE.Vector3(...p1));
    const coreMat = new THREE.MeshBasicMaterial({ color: hex, transparent: true, opacity: 0.92 });
    const core = new THREE.Mesh(new THREE.TubeGeometry(curve, 32, 0.020, 8, false), coreMat);
    const glass = new THREE.Mesh(
      new THREE.TubeGeometry(curve, 32, 0.044, 10, false),
      new THREE.MeshBasicMaterial({ color: hex, transparent: true, opacity: 0.22 })
    );
    core.userData.info = { name, meta };
    pickables.push(core);
    physGroup.add(glass, core);
    [p0, p1].forEach((pt) => {
      const f = new THREE.Mesh(new THREE.CylinderGeometry(0.06, 0.06, 0.05, 16), brassMat);
      f.position.set(pt[0], pt[1] - 0.01, pt[2]);
      physGroup.add(f);
    });
    return { curve, coreMat };
  }
  const physConduits = {
    a53_r50: makeConduit([-0.42, 0.08, -0.52], [0.62, 0.08, 0.42], 0.42, "#22d3ee", "OpenAMP Link 0", "A53 ↔ R5F_0 · BRAM_CH0 · 32 TX/RX Desc"),
    a53_r51: makeConduit([-0.32, 0.08, -0.52], [1.62, 0.08, 0.42], 0.56, "#fb923c", "OpenAMP Link 1", "A53 ↔ R5F_1 · BRAM_CH1 · 32 TX/RX Desc"),
    r50_r51: makeConduit([0.78, 0.08, -0.68], [1.46, 0.08, -0.68], 0.30, "#14b8a6", "OpenAMP Link 2", "R5F_0 ↔ R5F_1 · OCM 0xFFFE0000 · Direct"),
  };

  // --- Permanent Hardware Layer 3D Callout Labels ---
  addCallout("Cortex-A53 (0–1)", "Linux · Dual-UI", -1.42, 0.14, -0.76, "#3b82f6", "hw", { stemH: 14 });
  addCallout("Cortex-A53 (2–3)", "RT Isolated", -0.42, 0.14, -0.76, "#22d3ee", "hw", { stemH: 22 });
  const r50HwLabel = addCallout("Cortex-R5F_0", "TCM · 381 MHz", 0.62, 0.14, -0.76, "#f59e0b", "hw", { stemH: 14, id: "r50_hw" });
  const r51HwLabel = addCallout("Cortex-R5F_1", "TCM · 381 MHz", 1.62, 0.14, -0.76, "#fb923c", "hw", { stemH: 22, id: "r51_hw" });
  addCallout("OCM Link 2", "0xFFFE0000 · 32K", 1.12, 0.05, -0.24, "#14b8a6", "hw", { stemH: 10 });
  addCallout("PS-PL AXI Bridge", "FPD / LPD 32b", 0.00, 0.02, 0.16, "#fbbf24", "hw", { stemH: 10 });
  addCallout("PL 200 MHz Profiler", "0xA0010000 · 5 ns", -0.95, 0.14, 0.80, "#a78bfa", "hw", { stemH: 16 });
  addCallout("BRAM_CH0 · Link 0", "0xA0040000 · 32K", 0.62, 0.14, 0.80, "#38bdf8", "hw", { stemH: 14 });
  addCallout("BRAM_CH1 · Link 1", "0xA0050000 · 32K", 1.62, 0.14, 0.80, "#fb923c", "hw", { stemH: 22 });
  addCallout("Kria KV260 · xck26", "Carrier + K26C SOM", -1.95, -0.42, 2.35, "#2dd4bf", "hw", { hero: true, stemH: 12 });

  // --- UPPER TIER: HOLOGRAPHIC DYNAMIC 64-NODE LOGICAL TOPOLOGY ---
  const logicGroup = new THREE.Group();
  scene.add(logicGroup);
  let activeEdges = [];
  let gimbalRings = [];
  let logicTitleCallout = null;
  let n32Callout = null;

  function domColor(id) {
    if (id < 32) return 0x22d3ee;
    if (id < 48) return 0xf59e0b;
    return 0xfb923c;
  }
  function domHex(id) {
    if (id < 32) return "#22d3ee";
    if (id < 48) return "#f59e0b";
    return "#fb923c";
  }
  function domAnchor(id) {
    if (id < 32) return new THREE.Vector3(-0.42, 0.08, -0.76);
    if (id < 48) return new THREE.Vector3( 0.62, 0.08, -0.76);
    return new THREE.Vector3(1.62, 0.08, -0.76);
  }

  function clearGroup(g) {
    while (g.children.length > 0) {
      const c = g.children[0];
      g.remove(c);
      if (c.geometry) c.geometry.dispose();
      if (c.material) {
        if (Array.isArray(c.material)) c.material.forEach((m) => m.dispose());
        else c.material.dispose();
      }
    }
  }

  function computeLogicalPositions(ids, topoState, planeY) {
    const pos = {};
    const a53 = ids.filter((i) => i < 32);
    const r50 = ids.filter((i) => i >= 32 && i < 48);
    const r51 = ids.filter((i) => i >= 48);
    const placeArc = (arr, cx, cz, rad, a0, a1) => {
      arr.forEach((id, k) => {
        const t = arr.length <= 1 ? 0.5 : k / (arr.length - 1);
        const ang = a0 + (a1 - a0) * t;
        pos[id] = new THREE.Vector3(cx + Math.cos(ang) * rad, planeY, cz + Math.sin(ang) * rad);
      });
    };

    if (topoState === 4) { // PIPELINE_DAISY: clean elevated 8-stage S-curve conveyor
      ids.forEach((id, k) => {
        const t = ids.length <= 1 ? 0.5 : k / (ids.length - 1);
        pos[id] = new THREE.Vector3(-2.45 + t * 4.9, planeY + 0.08 + Math.sin(t * Math.PI) * 0.28, Math.sin(t * Math.PI * 2) * 0.58);
      });
    } else if (topoState === 2) { // STAR_HUB_SPOKE: elevated central hub beacon + crisp radial spoke ring
      pos[0] = new THREE.Vector3(0.0, planeY + 0.34, 0.0);
      const rest = ids.filter((i) => i !== 0);
      rest.forEach((id, k) => {
        const ang = (k / Math.max(1, rest.length)) * Math.PI * 2;
        pos[id] = new THREE.Vector3(Math.cos(ang) * 2.15, planeY, Math.sin(ang) * 1.25);
      });
    } else if (topoState === 3 || topoState === 6) { // RING_3CORE / FAILOVER: crisp equilateral 3-vertex triangle + cluster halos
      const tri = { 0: new THREE.Vector3(-1.35, planeY + 0.14, 0.45), 32: new THREE.Vector3(0.45, planeY + 0.14, -0.95), 48: new THREE.Vector3(1.65, planeY + 0.14, 0.55) };
      if (ids.includes(0)) pos[0] = tri[0].clone();
      if (ids.includes(32)) pos[32] = tri[32].clone();
      if (ids.includes(48)) pos[48] = tri[48].clone();
      placeArc(a53.filter((i) => i !== 0), -1.35, 0.45, 0.62, 0.3, Math.PI * 2 - 0.3);
      placeArc(r50.filter((i) => i !== 32), 0.45, -0.95, 0.52, -Math.PI, Math.PI - 0.5);
      placeArc(r51.filter((i) => i !== 48), 1.65, 0.55, 0.52, -Math.PI, Math.PI - 0.5);
    } else { // MESH_BITMASK: 3-zone structured bitmask lattice
      placeArc(a53, -1.30, -0.10, Math.min(0.95, 0.38 + a53.length * 0.032), 0.35, Math.PI * 2 - 0.35);
      placeArc(r50,  0.55, -0.58, Math.min(0.75, 0.30 + r50.length * 0.045), -Math.PI, Math.PI - 0.45);
      placeArc(r51,  1.80,  0.32, Math.min(0.75, 0.30 + r51.length * 0.045), -Math.PI, Math.PI - 0.45);
    }
    return pos;
  }

  function rebuildLogicalLayer() {
    clearGroup(logicGroup);
    clearLogicCallouts();
    activeEdges = [];
    gimbalRings = [];

    const planeY = 0.85 + explodeFactor * 1.50;
    const amask = BigInt(state.active_mask || "0x1");
    const fmask = BigInt(state.fault_mask || "0x0");
    const r0Fault = (fmask & 0x0000FFFF00000000n) !== 0n;
    const r1Fault = (fmask & 0xFFFF000000000000n) !== 0n;
    const anyFault = r0Fault || r1Fault;
    const ids = [];
    for (let i = 0; i < 64; i++) {
      if ((amask & (1n << BigInt(i))) !== 0n) ids.push(i);
    }
    if (!ids.includes(0)) ids.unshift(0);

    // Holographic glass deck + subtle frame + corner L-brackets
    const deck = new THREE.Mesh(
      new THREE.PlaneGeometry(5.9, 3.4),
      new THREE.MeshBasicMaterial({ color: 0x0ea5e9, transparent: true, opacity: 0.055, side: THREE.DoubleSide })
    );
    deck.rotation.x = -Math.PI / 2;
    deck.position.y = planeY - 0.14;
    logicGroup.add(deck);
    const deckFrame = new THREE.LineSegments(
      new THREE.EdgesGeometry(new THREE.BoxGeometry(5.9, 0.01, 3.4)),
      new THREE.LineBasicMaterial({ color: 0x38bdf8, transparent: true, opacity: 0.42 })
    );
    deckFrame.position.y = planeY - 0.14;
    logicGroup.add(deckFrame);

    // 3 subtle domain zone halos on logical deck (only for clustered topologies)
    if (state.topo_state !== 4 && state.topo_state !== 2) {
      [[-0.95, -0.35, 1.05, 0x22d3ee], [0.62, -0.45, 0.72, 0xf59e0b], [1.85, 0.15, 0.72, 0xfb923c]].forEach(([cx, cz, r, c]) => {
        const ring = new THREE.Mesh(
          new THREE.RingGeometry(r - 0.025, r, 48),
          new THREE.MeshBasicMaterial({ color: c, transparent: true, opacity: 0.25, side: THREE.DoubleSide })
        );
        ring.rotation.x = -Math.PI / 2;
        ring.position.set(cx, planeY - 0.13, cz);
        logicGroup.add(ring);
      });
    }

    const pos = computeLogicalPositions(ids, state.topo_state, planeY);

    ids.forEach((id) => {
      const faulted = (fmask & (1n << BigInt(id))) !== 0n;
      const isHub = (id === 0 || id === 32 || id === 48);
      const col = faulted ? 0xf43f5e : domColor(id);

      if (isHub) {
        const hubG = new THREE.Group();
        hubG.position.copy(pos[id]);
        const core = new THREE.Mesh(
          new THREE.OctahedronGeometry(0.14, 0),
          new THREE.MeshStandardMaterial({ color: col, emissive: col, emissiveIntensity: faulted ? 0.4 : 0.75, metalness: 0.5, roughness: 0.2, transparent: faulted, opacity: faulted ? 0.55 : 1.0 })
        );
        const gimbal = new THREE.Mesh(
          new THREE.TorusGeometry(0.21, 0.014, 8, 32),
          new THREE.MeshBasicMaterial({ color: faulted ? 0xf43f5e : col, transparent: true, opacity: 0.85 })
        );
        hubG.add(core, gimbal);
        logicGroup.add(hubG);
        gimbalRings.push({ ring: gimbal, speed: faulted ? 2.4 : 0.85 });
      } else {
        const m = new THREE.Mesh(
          new THREE.IcosahedronGeometry(0.072, 1),
          new THREE.MeshStandardMaterial({ color: col, emissive: col, emissiveIntensity: faulted ? 0.2 : 0.48, metalness: 0.35, roughness: 0.3, transparent: faulted, opacity: faulted ? 0.4 : 1.0 })
        );
        m.position.copy(pos[id]);
        logicGroup.add(m);
      }

      // Vertical optical affinity tether + glowing target pad on silicon die
      if (isHub || ids.length <= 20 || (id % 4 === 0)) {
        const anc = domAnchor(id);
        const lineGeo = new THREE.BufferGeometry().setFromPoints([anc, pos[id]]);
        const lineMat = new THREE.LineBasicMaterial({ color: col, transparent: true, opacity: faulted ? 0.16 : 0.28 });
        logicGroup.add(new THREE.Line(lineGeo, lineMat));
        if (isHub) {
          const pad = new THREE.Mesh(
            new THREE.RingGeometry(0.08, 0.12, 24),
            new THREE.MeshBasicMaterial({ color: col, transparent: true, opacity: faulted ? 0.3 : 0.7, side: THREE.DoubleSide })
          );
          pad.rotation.x = -Math.PI / 2;
          pad.position.set(anc.x, anc.y + 0.02, anc.z);
          logicGroup.add(pad);
        }
      }
    });

    // Routing edges (inner core + translucent outer glow jacket)
    const addEdge = (a, b, col = 0x38bdf8, op = 0.82) => {
      if (!pos[a] || !pos[b]) return;
      const mid = pos[a].clone().lerp(pos[b], 0.5);
      mid.y += 0.20;
      const curve = new THREE.QuadraticBezierCurve3(pos[a], mid, pos[b]);
      logicGroup.add(new THREE.Mesh(
        new THREE.TubeGeometry(curve, 24, 0.015, 6, false),
        new THREE.MeshBasicMaterial({ color: col, transparent: true, opacity: op })
      ));
      logicGroup.add(new THREE.Mesh(
        new THREE.TubeGeometry(curve, 24, 0.036, 8, false),
        new THREE.MeshBasicMaterial({ color: col, transparent: true, opacity: op * 0.24 })
      ));
      activeEdges.push(curve);
    };

    if (state.topo_state === 2) {
      ids.filter((i) => i !== 0).slice(0, 12).forEach((i) => addEdge(0, i, domColor(i), 0.78));
    } else if (state.topo_state === 3) {
      addEdge(0, 32, 0x22d3ee, 0.96);
      addEdge(32, 48, 0x14b8a6, 0.96);
      addEdge(48, 0, 0xfb923c, 0.96);
    } else if (state.topo_state === 6) {
      addEdge(0, 48, 0xf43f5e, 0.98);
      addEdge(48, 0, 0x10b981, 0.98);
      // Crimson X hazard above faulted logical hub N32
      if (pos[32]) {
        const lx = new THREE.Group();
        lx.position.copy(pos[32]).add(new THREE.Vector3(0, 0.05, 0));
        const lm = new THREE.MeshBasicMaterial({ color: 0xf43f5e });
        const b1 = new THREE.Mesh(new THREE.BoxGeometry(0.55, 0.04, 0.06), lm); b1.rotation.y = Math.PI / 4;
        const b2 = new THREE.Mesh(new THREE.BoxGeometry(0.55, 0.04, 0.06), lm); b2.rotation.y = -Math.PI / 4;
        lx.add(b1, b2);
        logicGroup.add(lx);
      }
    } else if (state.topo_state === 4) {
      for (let i = 0; i + 1 < ids.length; i++) addEdge(ids[i], ids[i + 1], 0xa78bfa, 0.92);
      // Add concise stage labels along pipeline
      [0, Math.floor(ids.length / 2), ids.length - 1].forEach((idx, k) => {
        const nid = ids[idx];
        if (pos[nid] && nid !== 0 && nid !== 32 && nid !== 48) {
          addCallout(k === 0 ? "IN" : k === 1 ? "MID STAGE" : "RETURN", `Hop ${idx}`, pos[nid].x, pos[nid].y + 0.16, pos[nid].z, "#a78bfa", "logic", { stemH: 10 });
        }
      });
    } else {
      ids.filter((i) => i !== 0).slice(0, 12).forEach((t) => addEdge(0, t, domColor(t), 0.72));
      if (pos[32] && pos[48]) addEdge(32, 48, 0x14b8a6, 0.95);
    }

    // Dynamic Logical Layer 3D Callout Labels
    logicTitleCallout = addCallout(
      `LOGICAL TOPOLOGY · ${state.topo_name || "RING_3CORE"}`,
      `${state.active_nodes || ids.length} Active Nodes · 0 OpenAMP Rebuilds`,
      -2.35, planeY + 0.05, -1.55, r0Fault ? "#f43f5e" : "#38bdf8", "logic", { hero: true, stemH: 10 }
    );
    if (pos[0]) addCallout("N0 · A53 Hub", "Entry / Sink", pos[0].x - 0.16, pos[0].y + 0.24, pos[0].z, "#22d3ee", "logic", { stemH: 30 });
    if (pos[32]) {
      n32Callout = addCallout(
        r0Fault ? "N32 · R5F_0 FAULTED" : "N32 · R5F_0 Router",
        r0Fault ? "Bypassed → N48" : "BRAM_CH0 + OCM",
        pos[32].x + 0.08, pos[32].y + 0.20, pos[32].z, r0Fault ? "#f43f5e" : "#f59e0b", "logic", { stemH: 12 }
      );
      if (r0Fault) n32Callout.el.classList.add("is-fault");
    }
    if (pos[48]) {
      const n48Callout = addCallout(
        r1Fault ? "N48 · R5F_1 FAULTED" : "N48 · R5F_1 Router",
        r1Fault ? "Bypassed → N32" : "BRAM_CH1 + OCM",
        pos[48].x, pos[48].y + 0.22, pos[48].z, r1Fault ? "#f43f5e" : "#fb923c", "logic", { stemH: 12 }
      );
      if (r1Fault) n48Callout.el.classList.add("is-fault");
    }

    // Hardware R5F_0 / R5F_1 fault & active-conduit dimming per topology
    r50Mod.edges.material.color.setHex(r0Fault ? 0xf43f5e : 0xf59e0b);
    r50FaultRing.material.opacity = r0Fault ? 0.95 : 0.0;
    r50FaultX.visible = r0Fault;
    r50HwLabel.el.classList.toggle("is-fault", r0Fault);
    r50HwLabel.titleEl.textContent = r0Fault ? "Cortex-R5F_0 [FAULT]" : "Cortex-R5F_0";
    r50HwLabel.subEl.textContent = r0Fault ? "Bypass active · 0 Rebuilds" : "TCM · 381 MHz";

    r51Mod.edges.material.color.setHex(r1Fault ? 0xf43f5e : 0xfb923c);
    r51FaultRing.material.opacity = r1Fault ? 0.95 : 0.0;
    r51FaultX.visible = r1Fault;
    r51HwLabel.el.classList.toggle("is-fault", r1Fault);
    r51HwLabel.titleEl.textContent = r1Fault ? "Cortex-R5F_1 [FAULT]" : "Cortex-R5F_1";
    r51HwLabel.subEl.textContent = r1Fault ? "Bypass active · 0 Rebuilds" : "TCM · 381 MHz";

    const starMode = state.topo_state === 2;
    physConduits.a53_r50.coreMat.color.setHex(r0Fault ? 0x7f1d1d : 0x22d3ee);
    physConduits.a53_r50.coreMat.opacity = r0Fault ? 0.35 : 0.95;
    physConduits.a53_r51.coreMat.color.setHex(r1Fault ? 0x7f1d1d : 0xfb923c);
    physConduits.a53_r51.coreMat.opacity = r1Fault ? 0.35 : 0.95;
    physConduits.r50_r51.coreMat.color.setHex(anyFault ? 0x7f1d1d : starMode ? 0x334155 : 0x14b8a6);
    physConduits.r50_r51.coreMat.opacity = (anyFault || starMode) ? 0.25 : 0.95;
  }

  // Glowing Energy Packet Capsules with Additive Halo Sprites
  const glowCyan = makeGlowTexture("#22d3ee");
  const glowAmber = makeGlowTexture("#f59e0b");
  const glowTeal = makeGlowTexture("#14b8a6");
  const glowWhite = makeGlowTexture("#ecfeff");

  function makePacket(hex, glowTex, scale = 0.28) {
    const g = new THREE.Group();
    g.add(new THREE.Mesh(new THREE.SphereGeometry(0.052, 10, 8), new THREE.MeshBasicMaterial({ color: hex })));
    const sp = new THREE.Sprite(new THREE.SpriteMaterial({ map: glowTex, blending: THREE.AdditiveBlending, transparent: true, opacity: 0.92 }));
    sp.scale.set(scale, scale, 1);
    g.add(sp);
    scene.add(g);
    return g;
  }

  const logicCaps = Array.from({ length: 6 }, () => makePacket(0xffffff, glowWhite, 0.26));
  const physCaps = [
    { mesh: makePacket(0x22d3ee, glowCyan, 0.30), key: "a53_r50", dir: 1 },
    { mesh: makePacket(0x30d158, glowTeal, 0.25), key: "a53_r50", dir: -1, biOnly: true },
    { mesh: makePacket(0xfb923c, glowAmber, 0.30), key: "a53_r51", dir: 1 },
    { mesh: makePacket(0x14b8a6, glowTeal, 0.26), key: "r50_r51", dir: 1 },
  ];

  // --- Mouse Orbit & Raycaster Hover Inspector ---
  const raycaster = new THREE.Raycaster();
  const pointer = new THREE.Vector2(-10, -10);
  const inspectorEl = document.getElementById("inspector-tip");

  renderer.domElement.addEventListener("pointerdown", (e) => { dragging = true; lastX = e.clientX; lastY = e.clientY; autoOrbit = false; });
  window.addEventListener("pointerup", () => { dragging = false; });
  window.addEventListener("pointermove", (e) => {
    pointer.x = (e.clientX / window.innerWidth) * 2 - 1;
    pointer.y = -(e.clientY / window.innerHeight) * 2 + 1;
    if (dragging) {
      targetYaw -= (e.clientX - lastX) * 0.0065;
      targetPitch = Math.max(0.18, Math.min(1.48, targetPitch + (e.clientY - lastY) * 0.0065));
      lastX = e.clientX; lastY = e.clientY;
      inspectorEl.classList.add("hidden");
      return;
    }
    raycaster.setFromCamera(pointer, camera);
    const hits = raycaster.intersectObjects(pickables, false);
    if (hits.length > 0 && hits[0].object.userData.info) {
      const info = hits[0].object.userData.info;
      inspectorEl.innerHTML = `<span class="it-badge">${info.name}</span><span class="it-meta">${info.meta}</span>`;
      inspectorEl.classList.remove("hidden");
    } else {
      inspectorEl.classList.add("hidden");
    }
  });
  renderer.domElement.addEventListener("wheel", (e) => {
    targetDist = Math.max(4.0, Math.min(18.0, targetDist + e.deltaY * 0.005));
  }, { passive: true });
  window.addEventListener("resize", () => {
    camera.aspect = window.innerWidth / window.innerHeight;
    camera.updateProjectionMatrix();
    renderer.setSize(window.innerWidth, window.innerHeight);
  });

  // --- Crisp HiDPI Charts ---
  function prepCanvas(id) {
    const cv = document.getElementById(id);
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const w = cv.clientWidth || 262;
    const h = cv.clientHeight || 106;
    if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) {
      cv.width = Math.round(w * dpr);
      cv.height = Math.round(h * dpr);
    }
    const ctx = cv.getContext("2d");
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    return { ctx, w, h };
  }

  function drawHist() {
    const { ctx, w, h } = prepCanvas("hist-cv");
    const bins = state.hist_bins || [];
    const padL = 8, padR = 6, padT = 14, padB = 16;
    const pw = w - padL - padR, ph = h - padT - padB;
    ctx.strokeStyle = "rgba(148,163,184,0.14)";
    ctx.lineWidth = 1;
    for (let g = 0; g <= 2; g++) {
      const gy = padT + (g / 2) * ph;
      ctx.beginPath(); ctx.moveTo(padL, gy); ctx.lineTo(w - padR, gy); ctx.stroke();
    }
    if (!bins.length) return;
    const mx = Math.max(1, ...bins);
    const bw = pw / bins.length;
    let peakIdx = 0, peakVal = 0;
    bins.forEach((v, i) => {
      if (v > peakVal) { peakVal = v; peakIdx = i; }
      const bh = (v / mx) * ph;
      ctx.fillStyle = i > 48 ? "#f43f5e" : i > 32 ? "#f59e0b" : "#22d3ee";
      ctx.fillRect(padL + i * bw + 0.3, padT + ph - bh, Math.max(1.5, bw - 0.8), bh);
    });
    const binUs = (state.bin_ns || 2560) / 1000;
    ctx.fillStyle = "#94a3b8";
    ctx.font = "9px ui-monospace, Consolas, monospace";
    ctx.fillText("0 µs", padL, h - 4);
    ctx.fillText(`${Math.round(binUs * 32)} µs`, w / 2 - 14, h - 4);
    ctx.fillText(`${Math.round(binUs * 64)} µs`, w - 38, h - 4);
    if (peakVal > 0) {
      ctx.fillStyle = "#e2e8f0";
      ctx.fillText(`peak ≈ ${(peakIdx * binUs).toFixed(1)} µs (${peakVal})`, padL, 10);
    }
  }

  function drawSweep() {
    const { ctx, w, h } = prepCanvas("sat-cv");
    const sw = state.sweep || [];
    if (sw.length < 2) {
      ctx.fillStyle = "#64748b";
      ctx.font = "10px ui-monospace, Consolas, monospace";
      ctx.fillText("Click RUN SATURATION SWEEP", Math.max(10, w / 2 - 80), h / 2 + 4);
      return;
    }
    const maxR = Math.max(1, ...sw.map((p) => p.rate_hz));
    const maxL = Math.max(1, ...sw.map((p) => p.rtt_p99_ns));
    const padL = 8, padR = 8, padT = 16, padB = 16;
    const sx = (r) => padL + (r / maxR) * (w - padL - padR);
    const sy = (l) => padT + (h - padT - padB) - (l / maxL) * (h - padT - padB);

    ctx.strokeStyle = "rgba(148,163,184,0.14)";
    ctx.beginPath(); ctx.moveTo(padL, padT + (h - padT - padB) / 2); ctx.lineTo(w - padR, padT + (h - padT - padB) / 2); ctx.stroke();

    ctx.strokeStyle = "#f43f5e"; ctx.lineWidth = 2;
    ctx.beginPath();
    sw.forEach((p, i) => (i === 0 ? ctx.moveTo(sx(p.rate_hz), sy(p.rtt_p99_ns)) : ctx.lineTo(sx(p.rate_hz), sy(p.rtt_p99_ns))));
    ctx.stroke();

    ctx.fillStyle = "#22d3ee";
    sw.forEach((p) => { ctx.beginPath(); ctx.arc(sx(p.rate_hz), sy(p.rtt_p99_ns), 2.5, 0, Math.PI * 2); ctx.fill(); });
    ctx.fillStyle = "#cbd5e1"; ctx.font = "9px ui-monospace, Consolas, monospace";
    ctx.fillText(`p99 max ${(maxL / 1000).toFixed(1)} µs`, padL, 11);
    ctx.fillStyle = "#94a3b8";
    ctx.fillText(`${Math.round(sw[0].rate_hz / 1000)} kHz`, padL, h - 4);
    ctx.fillText(`${Math.round(maxR / 1000)} kHz`, w - 42, h - 4);
    document.getElementById("lbl-sweep").textContent = `${sw.length} PTS`;
  }

  // --- Apply Live Telemetry ---
  let prevKey = "";
  function applyTelemetry(d) {
    if (!d) return;
    state = d;
    const mp = document.getElementById("mode-pill");
    mp.textContent = d.connected ? (d.is_silicon ? "KV260 SILICON" : "HOST SIL TWIN") : "OFFLINE";
    mp.className = "pill " + (d.connected ? (d.is_silicon ? "pill-ok" : "pill-amber") : "");
    document.getElementById("conn-dot").style.background = d.connected ? "#10b981" : "#f43f5e";
    document.getElementById("topo-pill").textContent = d.topo_name || "?";
    document.getElementById("rebuild-pill").textContent = `OPENAMP REBUILDS: ${d.openamp_rebuilds ?? 0}`;
    document.getElementById("epoch-pill").textContent = `EPOCH ${d.topo_epoch ?? 0}`;
    document.getElementById("nodes-pill").textContent = `${d.active_nodes ?? 0} / 64 NODES`;
    document.getElementById("pwr-pill").textContent = `${Number(d.power_w || 0).toFixed(2)} W`;
    document.getElementById("temp-pill").textContent = `${Number(d.temp_pl_c || 0).toFixed(1)} °C`;

    document.querySelectorAll(".tbtn[data-state]").forEach((btn) => {
      btn.classList.toggle("active", parseInt(btn.getAttribute("data-state"), 10) === d.topo_state);
    });

    document.getElementById("k-p50").textContent = fmtLat(d.rtt_p50_ns);
    document.getElementById("k-p99").textContent = fmtLat(d.rtt_p99_ns);
    document.getElementById("k-jit").textContent = fmtLat(d.jitter_ewma_ns);
    document.getElementById("k-jitmax").textContent = fmtLat(d.jitter_max_ns);
    document.getElementById("k-pwr").textContent = `${Number(d.power_w || 0).toFixed(2)} W`;
    document.getElementById("k-temp").textContent = `${Number(d.temp_pl_c || 0).toFixed(1)} °C`;
    document.getElementById("k-ctx0").textContent = fmtCount(d.ctx_sw_r5f0);
    document.getElementById("k-ctx1").textContent = fmtCount(d.ctx_sw_r5f1);
    document.getElementById("k-hb").textContent = fmtCount(d.r5f0_hb);
    document.getElementById("lbl-bin").textContent = `${Math.round(d.bin_ns || 2560)} ns/bin`;
    document.getElementById("hop-trace-box").textContent = `Hop Trace: [${(d.hop_trace || []).join(" → ")}]`;
    document.getElementById("status-msg").textContent =
      `Cmd: ${d.last_cmd || "READY"} · Completed: ${fmtCount(d.completed)} · Drops: ${d.dropped || 0} · R5F0/1 HB: ${fmtCount(d.r5f0_hb)}/${fmtCount(d.r5f1_hb)}`;

    // Live floating Test Stage Banner
    const tbEl = document.getElementById("test-banner");
    const anyFaultBanner = (BigInt(d.fault_mask || "0x0") & 0xFFFFFFFF00000000n) !== 0n;
    tbEl.classList.toggle("is-fault", anyFaultBanner);
    document.getElementById("tb-badge").textContent = (d.test_total > 0) ? `TEST ${d.test_step}/${d.test_total}` : (d.topo_name || "LIVE");
    document.getElementById("tb-title").textContent = d.test_banner || `${d.topo_name || "RING_3CORE"} · Live KV260 Silicon`;
    document.getElementById("tb-meta").textContent = `p50 ${fmtLat(d.rtt_p50_ns)} · p99 ${fmtLat(d.rtt_p99_ns)} · ${d.openamp_rebuilds ?? 0} Rebuilds`;
    const pctProg = (d.test_total > 0) ? Math.min(100, (d.test_step / d.test_total) * 100) : 100;
    document.getElementById("tb-prog").style.width = `${pctProg.toFixed(0)}%`;

    // Synchronized Evaluation Telemetry Strip + Roofline Bottleneck Bar
    const osLbls = ["BareMetal", "FreeRTOS V10.6", "Linux"];
    const thrLbls = ["1T-SPSC", "2T-SPSC", "4T-SPSC", "2T-MPSC", "4T-MPSC"];
    const dirLbls = ["UNI-SIMPLEX", "BI-HALF", "BI-FULL"];
    const bnLbls = ["A53-MMIO", "R5F-TCM", "OCM-L2", "PL-BRAM"];
    const osTxt = osLbls[d.exec_os_mode] || "BareMetal";
    const bnTxt = bnLbls[d.bottleneck_id] || "A53-MMIO";
    const roofPct = Math.max(0, Math.min(100, Number(d.roofline_pct || 0)));
    document.getElementById("eval-os").textContent = `OS: ${osTxt} (${d.rtos_tasks || 1}T)`;
    document.getElementById("eval-thr").textContent = thrLbls[d.thread_mode] || "1T-SPSC";
    document.getElementById("eval-dir").textContent = dirLbls[d.dir_mode] || "BI-HALF";
    document.getElementById("eval-pay").textContent = `${d.payload_bytes || 96} B`;
    document.getElementById("eval-p999").textContent = `p99.9: ${fmtLat(d.rtt_p999_ns || d.rtt_p99_ns)}`;
    document.getElementById("eval-edjp").textContent = `EDJP: ${Number(d.edjp_uj_msg || 0).toFixed(1)} µJ/msg`;
    document.getElementById("eval-bn").textContent = `BN: ${bnTxt} ${roofPct.toFixed(0)}%`;
    document.getElementById("k-bn").textContent = `${bnTxt} (${roofPct.toFixed(0)}%)`;
    document.getElementById("k-roof-bar").style.width = `${roofPct.toFixed(0)}%`;

    (d.cpu_pct || []).forEach((v, i) => {
      const pct = Math.max(0, Math.min(100, v || 0));
      const bar = document.getElementById(`cb-${i}`);
      const txt = document.getElementById(`ct-${i}`);
      if (bar) bar.style.width = `${pct.toFixed(0)}%`;
      if (txt) txt.textContent = `${pct.toFixed(0)}%`;
      if (cpuPillars[i]) {
        const h = 0.08 + (pct / 100) * 0.56;
        cpuPillars[i].scale.y = h / 0.12;
        cpuPillars[i].position.y = 0.05 + h * 0.5;
      }
    });

    (d.q_hwm_pct || []).forEach((v, i) => {
      const pct = Math.max(0, Math.min(100, v || 0));
      const bar = document.getElementById(`qb-${i}`);
      const txt = document.getElementById(`qt-${i}`);
      if (bar) {
        bar.style.width = `${pct.toFixed(0)}%`;
        bar.style.background = pct >= 80 ? "#f43f5e" : pct >= 50 ? "#f59e0b" : "#22d3ee";
      }
      if (txt) txt.textContent = `${pct.toFixed(0)}%`;
      if (qBars3D[i]) {
        const h = 0.05 + (pct / 100) * 0.48;
        qBars3D[i].scale.y = h / 0.08;
        qBars3D[i].position.y = 0.07 + h * 0.5;
        qBars3D[i].material.color.setHex(pct >= 80 ? 0xf43f5e : pct >= 50 ? 0xf59e0b : 0x38bdf8);
        qBars3D[i].material.emissive.setHex(pct >= 80 ? 0xf43f5e : pct >= 50 ? 0xf59e0b : 0x0ea5e9);
      }
    });

    const key = `${d.topo_state}:${d.active_mask}:${d.fault_mask}:${d.hop_count}`;
    if (key !== prevKey) {
      prevKey = key;
      rebuildLogicalLayer();
    }
    drawHist();
    drawSweep();
  }

  async function poll() {
    try {
      const r = await fetch("/api/state", { cache: "no-store" });
      if (r.ok) applyTelemetry(await r.json());
    } catch (_) {}
  }

  // --- Project 3D Callouts to Crisp HTML Overlay ---
  const tmpV = new THREE.Vector3();
  function updateCallouts() {
    const w = window.innerWidth, h = window.innerHeight;
    callouts.forEach((c) => {
      const show = labelMode === "all" || (labelMode === "hw" && c.group === "hw");
      if (!show) { c.el.style.opacity = "0"; return; }
      tmpV.copy(c.pos).project(camera);
      if (tmpV.z > 1 || tmpV.z < -1) { c.el.style.opacity = "0"; return; }
      const x = (tmpV.x * 0.5 + 0.5) * w;
      const y = (-tmpV.y * 0.5 + 0.5) * h;
      const outOfBounds = x < 30 || x > w - 30 || y < 56 || y > h - 30;
      c.el.style.opacity = outOfBounds ? "0" : "1";
      c.el.style.transform = `translate3d(${x.toFixed(1)}px, ${y.toFixed(1)}px, 0) translate(-50%, -100%)`;
    });
  }

  rebuildLogicalLayer();
  poll();
  setInterval(poll, 350);

  let t0 = performance.now();
  function animate(now) {
    requestAnimationFrame(animate);
    const t = (now - t0) * 0.001;
    if (autoOrbit) targetYaw += 0.0032;

    // Smooth camera damping
    camYaw += (targetYaw - camYaw) * 0.14;
    camPitch += (targetPitch - camPitch) * 0.14;
    camDist += (targetDist - camDist) * 0.14;

    const ty = 0.52 + explodeFactor * 0.45;
    camera.position.set(
      Math.sin(camYaw) * Math.cos(camPitch) * camDist,
      ty + Math.sin(camPitch) * camDist,
      Math.cos(camYaw) * Math.cos(camPitch) * camDist
    );
    camera.lookAt(0, ty, 0);

    // Subtle LED pulse & gimbal ring spin
    ethLedG.material.emissiveIntensity = 0.6 + Math.sin(t * 9) * 0.35;
    ethLedA.material.emissiveIntensity = 0.3 + Math.max(0, Math.sin(t * 14)) * 0.6;
    doneLed.material.emissiveIntensity = 0.7 + Math.sin(t * 3) * 0.25;
    gimbalRings.forEach((g, i) => {
      g.ring.rotation.x = t * g.speed + i;
      g.ring.rotation.y = t * g.speed * 0.7;
    });
    if (r50FaultRing.material.opacity > 0.1) {
      r50FaultRing.scale.setScalar(1.0 + Math.sin(t * 8) * 0.08);
    }
    if (r51FaultRing.material.opacity > 0.1) {
      r51FaultRing.scale.setScalar(1.0 + Math.sin(t * 8) * 0.08);
    }

    // Energy capsules flowing along real logical + physical paths
    if (activeEdges.length > 0) {
      logicCaps.forEach((m, i) => {
        const curve = activeEdges[i % activeEdges.length];
        const u = (t * 0.72 + i * 0.18) % 1.0;
        m.position.copy(curve.getPoint(u));
      });
    }
    const faultedR0 = (BigInt(state.fault_mask || "0x0") & 0x0000FFFF00000000n) !== 0n;
    const faultedR1 = (BigInt(state.fault_mask || "0x0") & 0xFFFF000000000000n) !== 0n;
    const isBiFull = (state.dir_mode === 2);
    physCaps.forEach((p, i) => {
      const blocked = (faultedR0 && (p.key === "a53_r50" || p.key === "r50_r51")) ||
                      (faultedR1 && (p.key === "a53_r51" || p.key === "r50_r51"));
      p.mesh.visible = !blocked && (!p.biOnly || isBiFull);
      const u = p.dir < 0 ? (1.0 - ((t * 0.92 + i * 0.25) % 1.0)) : ((t * 0.85 + i * 0.33) % 1.0);
      p.mesh.position.copy(physConduits[p.key].curve.getPoint(u));
    });

    renderer.render(scene, camera);
    updateCallouts();
  }
  requestAnimationFrame(animate);
})();
