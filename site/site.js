// SPDX-License-Identifier: GPL-3.0-or-later
"use strict";
const byId = (id) => document.getElementById(id);
const texts = JSON.parse(byId("texts").textContent);
const still = matchMedia("(prefers-reduced-motion: reduce)");

/* ---- the evening sea, drawn by the graphics card: at the top of the page and for the two eyes ---- */

const SKY = DUSK_COLORS.map(([at, color]) => [at, ...[1, 3, 5].map((i) => parseInt(color.slice(i, i + 2), 16) / 255)]);
const POSTS = [ // x, z, height, farthest first: each is drawn over the ones before
  [-9, -26, 2.3], [7.5, -22, 2.3], [-6.2, -15, 2.2], [5.2, -12.5, 2.2], [11, -6, 2.2], [-10.5, -4, 2.2],
  [-3.6, -8.6, 2.1], [6, -2.6, 2.1], [3.1, -5.6, 2.05], [-4.6, -1.6, 2.05], [-1.5, -3.3, 2.0], [1.55, -2.1, 1.95],
];
const number = (value) => value.toFixed(4);
const VERTEX = "attribute vec2 at; void main() { gl_Position = vec4(at, 0., 1.); }";
const AIR = `
float hash(vec2 p) { p = fract(p * vec2(123.34, 456.21)); p += dot(p, p + 45.32); return fract(p.x * p.y); }
float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p); f = f * f * (3. - 2. * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y);
}
vec3 sky(vec3 d, float sharp) {
  float up = max(asin(clamp(d.y, -1., 1.)) * 57.3, 0.), t = 1. - clamp(up / 46., 0., 1.);
  vec3 c = vec3(${SKY[0].slice(1).map(number)});
${SKY.slice(1).map((stop, i) => `  c = mix(c, vec3(${stop.slice(1).map(number)}), smoothstep(${number(SKY[i][0])}, ${number(stop[0])}, t));`).join("\n")}
  float side = clamp(-d.z * .5 + .5, 0., 1.);
  c = mix(vec3(.10, .19, .24) + .10 * t, c, smoothstep(.12, .98, side));
  float around = atan(d.x, -d.z), wisps = noise(vec2(around * 5., up * .55)) * noise(vec2(around * 11. + 7., up * 1.1));
  c += vec3(.55, .30, .22) * smoothstep(.22, .75, wisps) * smoothstep(1., 7., up) * smoothstep(34., 12., up) * side * .8;
  float near = acos(clamp(dot(d, SUN), -1., 1.)) * 57.3;
  c += vec3(1., .62, .36) * (.55 * exp(-near / 5.) + .20 * exp(-near / 17.));
  c = mix(c, mix(vec3(.96, .50, .31), vec3(1., .74, .54), smoothstep(1., 6., up)), smoothstep(DISC, DISC - sharp, near));
  vec2 cell = vec2(around * 34., up * .62), id = floor(cell);
  float star = hash(id);
  if (star > .925 && up > 14.) {
    vec2 off = fract(cell) - .5 - (vec2(hash(id + 3.), hash(id + 9.)) - .5) * .7;
    off.x *= cos(up / 57.3);
    c += vec3(.8, .88, .9) * smoothstep(.04 + .045 * hash(id + 5.), 0., length(off)) * smoothstep(14., 36., up);
  }
  float land = max(0., noise(vec2(around * 7., 3.)) + .16 * noise(vec2(around * 31., 8.)) + .05 * noise(vec2(around * 90., 5.)) - .5) * 7.5 * smoothstep(.25, .7, abs(around));
  return mix(c, vec3(.13, .15, .19) + .16 * side * vec3(1., .5, .4), smoothstep(land, land - sharp * .6, up) * smoothstep(.02, .3, land));
}
vec3 bounce(vec3 d, vec2 w, float far) { // where the look goes after the water
  float calm = 1. / (1. + far * .11 + far * far * .0016);
  vec2 wave = vec2(noise(w * vec2(1.1, 2.6) + time * .35) - .5, noise(w * vec2(1.7, 3.9) - time * .28 + 9.) - .5)
            + .5 * vec2(noise(w * vec2(4.1, 8.) + time * .6) - .5, noise(w * vec2(5., 9.) - time * .5) - .5);
  vec3 r = reflect(d, normalize(vec3(wave.x * .16 * calm, 1., wave.y * .34 * calm + .0001)));
  r.y = abs(r.y);
  return r;
}
vec3 deep(vec3 c, vec3 d) {
  return mix(vec3(.030, .080, .100), c * vec3(.86, .82, .84), .22 + .68 * pow(1. - max(-d.y, 0.), 3.));
}`;
const EYES = `precision highp float;
uniform vec4 box; uniform vec2 head; uniform float eye, time, corner;
const vec3 SUN = vec3(0., .0610, -.9981);
const float DISC = 3.1;
${AIR}
void post(inout vec3 c, vec3 from, vec3 d, vec3 p, float pixel, float strength) {
  vec2 flat2 = normalize(d.xz), to = p.xy - from.xz;
  float along = dot(to, flat2), away = abs(to.x * flat2.y - to.y * flat2.x), slope = d.y / length(d.xz);
  if (along > 0.) {
    float soft = along * pixel, y = from.y + slope * along;
    float body = smoothstep(.062 + soft, .062 - soft, away) * smoothstep(p.z + soft, p.z - soft, y) * step(0., y);
    float rim = smoothstep(.02, .062, away);
    c = mix(c, vec3(.055, .075, .09) + vec3(.5, .24, .14) * rim * (.35 + .65 * smoothstep(p.z - 1.1, p.z, y)), body * strength);
    vec2 lamp = vec2(away, y - p.z - .11);
    c = mix(c, vec3(1., .86, .66), smoothstep(.115 + soft, .115 - soft, length(lamp)) * strength);
    c += vec3(1., .55, .28) * .36 * exp(-length(lamp) * 6.5) * strength;
  }
}
void posts(inout vec3 c, vec3 from, vec3 d, float pixel, float strength) {
${POSTS.map((post) => `  post(c, from, d, vec3(${post.map(number)}), pixel, strength);`).join("\n")}
}
void main() {
  vec2 p = gl_FragCoord.xy - box.xy, half2 = box.zw * .5, q = (p - half2) / half2.y * .86;
  float pixel = 1. / half2.y;
  vec3 d = normalize(vec3(q, -1.));
  float a = head.y, b = head.x;
  d.yz = mat2(cos(a), -sin(a), sin(a), cos(a)) * d.yz;
  d.xz = mat2(cos(b), sin(b), -sin(b), cos(b)) * d.xz;
  vec3 from = vec3(cos(b) * eye, 1.62, sin(b) * eye), c;
  if (d.y >= -.0004) c = sky(d, .35);
  else {
    float far = from.y / -d.y;
    vec2 w = from.xz + d.xz * far;
    vec3 r = bounce(d, w, far);
    c = sky(r, 2.5);
    posts(c, vec3(w.x, 0., w.y), r, .02, .75);
    c = deep(c, d);
  }
  posts(c, from, d, pixel, 1.);
  c += (hash(gl_FragCoord.xy) - .5) / 160.;
  vec2 edge = abs(p - half2) - half2 + corner;
  float inside = clamp(.5 - (length(max(edge, 0.)) + min(max(edge.x, edge.y), 0.) - corner), 0., 1.);
  c *= 1. - .22 * smoothstep(.75, 1.35, length((p - half2) / half2));
  gl_FragColor = vec4(c * inside, inside);
}`;

// The visor and the sun are where the drawing of the page has them; the sea gives both back.
const OPENING = `precision highp float;
uniform vec2 sun; uniform vec3 visor; uniform float horizon, focal, disc, time;
#define SUN normalize(vec3(0., (sun.y - horizon) / focal, -1.))
#define DISC disc
${AIR}
float inVisor(vec2 p, float soft) {
  vec2 q = (p - visor.xy) / visor.z;
  vec2 e = abs(q - vec2(0., 16.5)) - vec2(23., 13.) + 9.;
  float body = length(max(e, 0.)) + min(max(e.x, e.y), 0.) - 9.;
  return smoothstep(soft, -soft, max(body, 12.5 - length(q + vec2(0., .624))));
}
void main() {
  vec3 d = normalize(vec3((gl_FragCoord.x - sun.x) / focal, (gl_FragCoord.y - horizon) / focal, -1.)), c;
  if (d.y >= 0.) c = sky(d, .22);
  else {
    float far = 1.62 / max(-d.y, .0004);
    vec3 r = bounce(d, d.xz * far, far);
    c = sky(r, 2.2);
    vec2 back = vec2(sun.x, horizon) + r.xy / max(-r.z, .05) * focal;
    c = mix(c, vec3(.40, .46, .50), inVisor(back, 1.1) * .62);
    c = deep(c, d);
    c += vec3(.95, .50, .28) * .22 * exp(-abs(d.y) * 60.) * exp(-abs(d.x) * 1.8);
  }
  gl_FragColor = vec4(c + (hash(gl_FragCoord.xy) - .5) / 160., 1.);
}`;

/** A canvas with one shader: {gl, at: its values}, or null where that is not possible. */
function painter(canvas, fragment, names) {
  const gl = canvas.getContext("webgl", { alpha: true, antialias: false, powerPreference: "low-power" });
  if (!gl) return null;
  const program = gl.createProgram();
  for (const [kind, source] of [[gl.VERTEX_SHADER, VERTEX], [gl.FRAGMENT_SHADER, fragment]]) {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    gl.attachShader(program, shader);
  }
  gl.bindAttribLocation(program, 0, "at");
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) return null;
  gl.useProgram(program);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
  return { gl, at: Object.fromEntries(names.map((name) => [name, gl.getUniformLocation(program, name)])) };
}

/* ---- the opening ---- */

function opening() {
  const canvas = byId("sea"), place = byId("sunset"), pause = byId("pause"), stage = canvas.parentElement;
  let paint = painter(canvas, OPENING, ["sun", "visor", "horizon", "focal", "disc", "time"]);
  if (!paint) return;
  let began = 0, clock = 0, before = 0, visible = true, paused = still.matches, asked = false;

  function draw(now) {
    asked = false;
    const { gl, at } = paint;
    if (gl.isContextLost() || !visible) return;
    if (now - before < 30) return ask(); // 30 pictures a second are enough for a calm sea
    began ||= now;
    if (!paused) clock += Math.min(now - before, 100) / 1000;
    before = now;
    const scale = Math.min(devicePixelRatio || 1, 1.25);
    const width = Math.round(stage.clientWidth * scale), height = Math.round(stage.clientHeight * scale);
    if (canvas.width !== width || canvas.height !== height) canvas.width = width, canvas.height = height;
    gl.viewport(0, 0, width, height);
    // The drawing: 600 x 430, with the horizon 230 under its top and 6 to each unit of the logo.
    const from = stage.getBoundingClientRect(), box = place.getBoundingClientRect(), unit = box.width / 600 * scale;
    const x = (box.left - from.left) * scale + 300 * unit, horizon = height - (box.top - from.top) * scale - 230 * unit;
    const left = still.matches ? 0 : Math.max(0, 1 - (now - began) / 3200) ** 3;
    const focal = (height - horizon) / 0.84;
    gl.uniform2f(at.sun, x, horizon + (30 + 250 * left) * unit);
    gl.uniform3f(at.visor, x, horizon + 30 * unit, 6 * unit);
    gl.uniform1f(at.horizon, horizon);
    gl.uniform1f(at.focal, focal);
    gl.uniform1f(at.disc, Math.atan(45 * unit / focal) * 180 / Math.PI);
    gl.uniform1f(at.time, 20 + clock);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    stage.classList.add("live");
    if (!paused || left) ask();
  }
  const ask = () => { if (!asked) asked = true, requestAnimationFrame(draw); };

  pause.hidden = still.matches;
  pause.addEventListener("click", () => {
    paused = !paused;
    pause.setAttribute("aria-pressed", paused);
    ask();
  });
  canvas.addEventListener("webglcontextlost", (event) => { event.preventDefault(); stage.classList.remove("live"); });
  canvas.addEventListener("webglcontextrestored", () => {
    paint = painter(canvas, OPENING, ["sun", "visor", "horizon", "focal", "disc", "time"]) || paint;
    ask();
  });
  new ResizeObserver(ask).observe(stage);
  new IntersectionObserver(([entry]) => { visible = entry.isIntersecting; if (visible) ask(); }).observe(stage);
}

/* ---- turn your head ---- */

function eyes() {
  const canvas = byId("eyes"), turn = byId("turn"), tilt = byId("tilt"), wire = byId("wire");
  const seen = { turn: 0, tilt: 0 };
  let gl, at, asked = false, until = 0, visible = false, touring = 0, sent = 0;

  function prepare() {
    const paint = painter(canvas, EYES, ["box", "head", "eye", "time", "corner"]);
    gl = paint?.gl;
    at = paint?.at;
    canvas.classList.toggle("drawn", !!gl);
  }

  function draw(now) {
    asked = false;
    if (!gl || gl.isContextLost() || !visible) return;
    if (touring) tour(now);
    // The picture follows the head a little later, as it does over a network.
    const step = still.matches ? 1 : 0.16;
    seen.turn += (turn.value - seen.turn) * step;
    seen.tilt += (tilt.value - seen.tilt) * step;
    const scale = Math.min(devicePixelRatio || 1, 1.5);
    const width = Math.round(canvas.clientWidth * scale), height = Math.round(canvas.clientHeight * scale);
    if (canvas.width !== width || canvas.height !== height) canvas.width = width, canvas.height = height;
    const gap = Math.round(width * 0.016), wide = (width - gap) / 2, rad = Math.PI / 180;
    gl.enable(gl.SCISSOR_TEST);
    gl.uniform2f(at.head, seen.turn * rad, -seen.tilt * rad);
    gl.uniform1f(at.time, still.matches ? 3 : now / 1000 % 600);
    gl.uniform1f(at.corner, Math.min(wide, height) * 0.13);
    for (const [x, eye] of [[0, -0.034], [wide + gap, 0.034]]) {
      gl.viewport(x, 0, wide, height);
      gl.scissor(x, 0, wide, height);
      gl.uniform4f(at.box, x, 0, wide, height);
      gl.uniform1f(at.eye, eye);
      gl.drawArrays(gl.TRIANGLES, 0, 3);
    }
    const moving = Math.abs(turn.value - seen.turn) + Math.abs(tilt.value - seen.tilt) > 0.05;
    if (touring || moving || (!still.matches && now < until)) ask();
  }

  const ask = () => { if (!asked) asked = true, requestAnimationFrame(draw); };

  /** What goes to the PS5 and what comes back, once per movement. */
  function send() {
    const now = performance.now();
    if (still.matches || now - sent < 650) return;
    sent = now;
    const run = (selector, back, delay) => wire.querySelector(selector).animate(
      back ? [{ clipPath: "inset(0 100% 0 0)" }, { clipPath: "inset(0 0 0 0)", offset: 0.6 }, { clipPath: "inset(0 0 0 100%)" }]
           : [{ clipPath: "inset(0 0 0 100%)" }, { clipPath: "inset(0 0 0 0)", offset: 0.6 }, { clipPath: "inset(0 100% 0 0)" }],
      { duration: 620, delay, easing: "ease-out" });
    run(".out i", false, 0); // the headset is on the right: this one goes left
    run(".back i", true, 260);
  }

  function moved() {
    until = performance.now() + 4000; // then the water rests
    send();
    ask();
  }

  function tour(now) {
    const t = (now - touring) / 3400;
    if (t >= 1) return void (touring = 0, turn.value = 0, tilt.value = 0, moved());
    turn.value = -30 * Math.sin(t * Math.PI * 2) * (1 - t * 0.35);
    tilt.value = 4 * Math.sin(t * Math.PI);
    send();
  }

  for (const input of [turn, tilt]) input.addEventListener("input", () => { touring = 0; moved(); });
  byId("ahead").addEventListener("click", () => { touring = 0; turn.value = tilt.value = 0; moved(); });
  let last = null;
  canvas.addEventListener("pointerdown", (event) => {
    touring = 0;
    last = [event.clientX, event.clientY, +turn.value, +tilt.value];
    canvas.setPointerCapture(event.pointerId);
  });
  canvas.addEventListener("pointermove", (event) => {
    if (!last) return;
    const degrees = 150 / canvas.clientWidth;
    turn.value = last[2] - (event.clientX - last[0]) * degrees;
    tilt.value = last[3] + (event.clientY - last[1]) * degrees;
    moved();
  });
  for (const end of ["pointerup", "pointercancel"]) canvas.addEventListener(end, () => { last = null; });
  canvas.addEventListener("webglcontextlost", (event) => { event.preventDefault(); canvas.classList.remove("drawn"); });
  canvas.addEventListener("webglcontextrestored", () => { prepare(); ask(); });
  new ResizeObserver(ask).observe(canvas);

  let first = true;
  new IntersectionObserver(([entry]) => {
    visible = entry.isIntersecting;
    if (!visible) return;
    if (first) {
      first = false;
      prepare();
      if (!still.matches && gl) touring = performance.now();
    }
    ask();
  }, { threshold: 0.35 }).observe(canvas);
}

/* ---- would yours work ---- */

function check() {
  const form = byId("yours"), answer = byId("answer"), next = byId("next");
  const update = () => {
    const chosen = [...form.querySelectorAll("input:checked")];
    const untried = chosen.filter((input) => !("tried" in input.dataset));
    const state = chosen[0].value === "pc" ? "no" : untried.length ? "unknown" : "yes";
    let why = texts[`check.${state}_text`];
    if (state === "yes") why += " " + texts[`games.${chosen[2].value}`];
    if (state === "unknown") why = why.replace("{what}", untried.map((input) => input.value).join(", "));
    answer.dataset.state = state;
    answer.querySelector(".verdict").textContent = texts[`check.${state}`];
    answer.querySelector(".why").textContent = why;
    next.textContent = texts[{ yes: "check.install", unknown: "check.report", no: "check.adapt" }[state]];
    next.href = next.dataset[state];
  };
  form.addEventListener("change", update);
  form.addEventListener("submit", (event) => event.preventDefault());
  update(); // the browser may bring back what was chosen before
}

/* ---- copy the command ---- */

function copy() {
  const button = byId("copy");
  if (!navigator.clipboard) return;
  button.hidden = false;
  button.addEventListener("click", async () => {
    try {
      await navigator.clipboard.writeText(byId("command").textContent);
      button.textContent = texts["install.copied"];
      setTimeout(() => { button.textContent = texts["install.copy"]; }, 2000);
    } catch { // not allowed: the text can still be selected
      getSelection().selectAllChildren(byId("command"));
    }
  });
}

opening();
eyes();
check();
copy();
