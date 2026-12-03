/* Stereoscope demo: show a stereo pair in a browser, three ways. */
(() => {
  "use strict";
  const PHOTOS = window.STEREO_PHOTOS || [];
  const WIGGLE_MS = 140;
  const GAP = 16;           // between the two pictures in cross-eye view
  const HINTS = {
    wiggle: "Flicks between the left and right eye, so the depth shows as a rocking motion. Whatever stays still sits at the screen; the rest is in front or behind.",
    anaglyph: "For red–cyan 3D glasses, red over the left eye.",
    cross: "The right eye's picture is on the left. Cross your eyes until the two pictures overlap as a third one in the middle, then hold it until it sharpens. Stepping back from the screen makes it easier.",
  };

  const $ = (id) => document.getElementById(id);
  const canvas = $("view"), ctx = canvas.getContext("2d", { willReadFrequently: true });
  const stage = $("stage"), depthIn = $("depth"), depthOut = $("depth-out");
  const modeButtons = [...document.querySelectorAll("[data-mode]")];
  const cache = new Map();  // index -> Promise<{left, right}>

  let index = 0, mode = "wiggle", depth = 0, eyes = null, ana = null, timer = 0, showRight = false;

  try { mode = localStorage.getItem("stereoscope-mode") || ""; } catch { mode = ""; }
  if (!HINTS[mode]) mode = matchMedia("(prefers-reduced-motion: reduce)").matches ? "cross" : "wiggle";
  const fromHash = parseInt(location.hash.slice(1), 10) - 1;
  if (fromHash >= 0 && fromHash < PHOTOS.length) index = fromHash;

  function image(src) {
    return new Promise((resolve, reject) => {
      const im = new Image();
      im.onload = () => resolve(im);
      im.onerror = () => reject(new Error(src));
      im.src = src;
    });
  }
  function load(i) {
    if (!cache.has(i)) {
      const p = PHOTOS[i];
      const pr = Promise.all([image(p.dir + "/left.jpg"), image(p.dir + "/right.jpg")])
        .then(([left, right]) => ({ left, right }));
      pr.catch(() => cache.delete(i));
      cache.set(i, pr);
    }
    return cache.get(i);
  }

  /* The part of each eye to draw: sliding them apart moves the photo nearer or further. */
  function crops() {
    const w = eyes.left.naturalWidth, h = eyes.left.naturalHeight;
    // One depth step is one pixel of the 3DS screen, whatever size this copy of the photo is.
    const s = -Math.round(depth * Math.max(w / 400, h / 240)), cw = w - Math.abs(s);
    return { w: cw, h, lx: s > 0 ? s : 0, rx: s < 0 ? -s : 0 };
  }

  function draw() {
    if (!eyes) return;
    const c = crops();
    if (mode === "cross") {
      size(c.w * 2 + GAP, c.h);
      ctx.fillStyle = "#000";
      ctx.fillRect(0, 0, canvas.width, canvas.height);
      ctx.drawImage(eyes.right, c.rx, 0, c.w, c.h, 0, 0, c.w, c.h);
      ctx.drawImage(eyes.left, c.lx, 0, c.w, c.h, c.w + GAP, 0, c.w, c.h);
    } else if (mode === "anaglyph") {
      size(c.w, c.h);
      if (!ana || ana.key !== `${index}:${depth}`) ana = { key: `${index}:${depth}`, data: anaglyph(c) };
      ctx.putImageData(ana.data, 0, 0);
    } else {
      size(c.w, c.h);
      const eye = showRight ? eyes.right : eyes.left;
      ctx.drawImage(eye, showRight ? c.rx : c.lx, 0, c.w, c.h, 0, 0, c.w, c.h);
    }
  }

  function size(w, h) {
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
    stage.classList.toggle("wide", mode === "cross");
  }

  /* Half-colour anaglyph: the left eye's brightness in red, the right eye's green and blue. */
  function anaglyph(c) {
    ctx.drawImage(eyes.left, c.lx, 0, c.w, c.h, 0, 0, c.w, c.h);
    const l = ctx.getImageData(0, 0, c.w, c.h);
    ctx.drawImage(eyes.right, c.rx, 0, c.w, c.h, 0, 0, c.w, c.h);
    const r = ctx.getImageData(0, 0, c.w, c.h);
    const a = l.data, b = r.data;
    for (let i = 0; i < b.length; i += 4) b[i] = 0.299 * a[i] + 0.587 * a[i + 1] + 0.114 * a[i + 2];
    return r;
  }

  function animate() {
    clearInterval(timer);
    timer = 0;
    showRight = false;
    if (mode === "wiggle" && !document.hidden) {
      timer = setInterval(() => { showRight = !showRight; draw(); }, WIGGLE_MS);
    }
  }

  async function show(i) {
    index = (i + PHOTOS.length) % PHOTOS.length;
    const p = PHOTOS[index];
    $("title").textContent = p.title;
    const by = $("by");
    by.textContent = "";
    by.append(p.by + " · ");
    const lic = document.createElement("a");
    lic.href = p.licence_url; lic.rel = "noopener"; lic.textContent = p.licence;
    by.append(lic);
    const pad = (n) => String(n).padStart(2, "0");
    $("count").textContent = `${pad(index + 1)} / ${pad(PHOTOS.length)}`;
    canvas.setAttribute("aria-label", `${p.title}, in 3D`);
    for (const b of document.querySelectorAll(".strip button")) {
      const on = Number(b.dataset.i) === index;
      b.setAttribute("aria-current", on ? "true" : "false");
      if (on) {  // scroll the filmstrip only, never the page
        const li = b.parentElement, s = li.parentElement;
        if (li.offsetLeft < s.scrollLeft || li.offsetLeft + li.offsetWidth > s.scrollLeft + s.clientWidth) {
          s.scrollTo({ left: li.offsetLeft - (s.clientWidth - li.offsetWidth) / 2, behavior: "smooth" });
        }
      }
    }
    history.replaceState(null, "", "#" + (index + 1));
    const wanted = index;
    const slow = setTimeout(() => { $("loading").hidden = false; }, 250);
    try {
      const got = await load(wanted);
      if (wanted !== index) return;
      eyes = got; ana = null;
      draw();
    } catch {
      if (wanted === index) $("loading").textContent = "This photo didn't load. Try the next one.";
    } finally {
      clearTimeout(slow);
      if (wanted === index && eyes) $("loading").hidden = true;
    }
    load((index + 1) % PHOTOS.length);
    load((index - 1 + PHOTOS.length) % PHOTOS.length);
  }

  function setMode(m) {
    mode = m;
    try { localStorage.setItem("stereoscope-mode", m); } catch { /* private browsing */ }
    for (const b of modeButtons) b.setAttribute("aria-pressed", b.dataset.mode === m ? "true" : "false");
    $("mode-hint").textContent = HINTS[m];
    animate();
    draw();
  }

  function setDepth(v) {
    depth = Math.max(-24, Math.min(24, v));
    depthIn.value = depth;
    depthOut.textContent = depth > 0 ? "+" + depth : String(depth);
    ana = null;
    draw();
  }

  /* Filmstrip */
  const strip = $("strip");
  PHOTOS.forEach((p, i) => {
    const li = document.createElement("li");
    const b = document.createElement("button");
    b.type = "button"; b.dataset.i = i; b.setAttribute("aria-label", p.title);
    const im = document.createElement("img");
    im.src = p.dir + "/thumb.jpg"; im.alt = ""; im.width = 116; im.height = 87; im.loading = "lazy";
    const num = document.createElement("span");
    num.textContent = String(i + 1).padStart(2, "0");
    b.append(im, num);
    b.addEventListener("click", () => show(i));
    li.append(b);
    strip.append(li);
  });

  modeButtons.forEach((b) => b.addEventListener("click", () => setMode(b.dataset.mode)));
  depthIn.addEventListener("input", () => setDepth(Number(depthIn.value)));
  depthIn.addEventListener("dblclick", () => setDepth(0));
  $("prev").addEventListener("click", () => show(index - 1));
  $("next").addEventListener("click", () => show(index + 1));
  document.addEventListener("keydown", (e) => {
    if (e.target instanceof HTMLInputElement || e.altKey || e.ctrlKey || e.metaKey) return;
    if (e.key === "ArrowLeft") { show(index - 1); e.preventDefault(); }
    else if (e.key === "ArrowRight") { show(index + 1); e.preventDefault(); }
    else if (e.key === "1" || e.key === "2" || e.key === "3") setMode(["wiggle", "anaglyph", "cross"][e.key - 1]);
  });
  document.addEventListener("visibilitychange", animate);

  /* Swipe the photo on a touch screen */
  let touchX = null;
  stage.addEventListener("touchstart", (e) => { touchX = e.touches.length === 1 ? e.touches[0].clientX : null; }, { passive: true });
  stage.addEventListener("touchend", (e) => {
    if (touchX === null) return;
    const dx = e.changedTouches[0].clientX - touchX;
    touchX = null;
    if (Math.abs(dx) > 50) show(index + (dx < 0 ? 1 : -1));
  });

  $("total").textContent = `${PHOTOS.length} photos`;
  if (!PHOTOS.length) { $("title").textContent = "No photos in this demo."; return; }
  setMode(mode);
  setDepth(0);
  show(index);
})();
