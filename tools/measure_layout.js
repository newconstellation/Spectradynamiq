// Measures every control of the HTML mockup (1280x904 panel) and writes
// tools/mockup-layout.json, which tools/gen_layout.py turns into
// source/ui/LayoutData.h.
//
//   node tools/measure_layout.js path/to/dynamiq-mockup.html
//
// The mockup builds its controls in script; a few attributes are added to a
// copy of it (data-p on knobs, switches and toggles) so each can be named.
const fs = require("fs");
const path = require("path");
const os = require("os");
const { chromium } = require("playwright");

(async () => {
  const src = fs.readFileSync(process.argv[2], "utf8")
    .replace('const el = document.createElement("div"); el.className = "ctl";',
             'const el = document.createElement("div"); el.className = "ctl"; el.dataset.p = spec.p;')
    .replace('const g = document.createElement("div"); g.className = "seg " + cls; g.setAttribute("role", "group");',
             'const g = document.createElement("div"); g.className = "seg " + cls; g.setAttribute("role", "group"); g.dataset.p = p;')
    .replace('const b = document.createElement("button"); b.type = "button"; b.className = "tog " + cls; b.textContent = label;',
             'const b = document.createElement("button"); b.type = "button"; b.className = "tog " + cls; b.textContent = label; b.dataset.p = p;');
  const tmp = path.join(fs.mkdtempSync(path.join(os.tmpdir(), "dmq-")), "mockup.html");
  fs.writeFileSync(tmp, src);

  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1400, height: 1000 } });
  await page.emulateMedia({ reducedMotion: "reduce" });
  await page.goto("file://" + tmp);
  await page.evaluate(() => document.fonts.ready);
  await page.waitForTimeout(500);

  const data = await page.evaluate(() => {
    const root = document.getElementById("plugin").getBoundingClientRect();
    const r = el => { const b = el.getBoundingClientRect(); return [b.left - root.left, b.top - root.top, b.width, b.height].map(v => Math.round(v * 10) / 10); };
    const items = [];
    const add = (kind, p, el, extra = {}) => { if (el) items.push({ kind, p, r: r(el), ...extra }); };

    document.querySelectorAll(".ctl[data-p]").forEach(c => add("knob", c.dataset.p, c, { k: r(c.querySelector(".knob")) }));
    document.querySelectorAll(".seg[data-p]").forEach(s => add("seg", s.dataset.p, s, { n: s.children.length, b: [...s.children].map(r) }));
    document.querySelectorAll(".tog[data-p]").forEach(t => { if (t.dataset.p !== "bypass") add("tog", t.dataset.p, t); });
    document.querySelectorAll(".deck .strip").forEach((s, i) => {
      const h = s.querySelector("h3");
      add("strip", String(i), s, { h: r(h) });
      add("stripNum", String(i), h.querySelector(".num"));
      add("stripSub", String(i), h.querySelector(".sub"));
      add("swatch", String(i), h.querySelector(".swatch"));
      add("plate", String(i), s.querySelector(".plate"));
      add("hint", String(i), s.querySelector(".hint"));
      add("toneLabel", String(i), s.querySelector(".tone > .lbl"));
      const g = s.querySelector(".sgr");
      if (g) {
        add("sgrTicks", String(i), g.querySelector(".ticks"));
        add("sgrBars", String(i), g.querySelector(".bars"));
        add("sgrRo", String(i), g.querySelector(".ro"));
      }
    });
    add("named", "relLabel", document.querySelector(".timing > .lbl"));
    add("named", "relNote", document.getElementById("relNote"));
    add("named", "up", document.getElementById("upPanel"));
    add("named", "upTitle", document.querySelector("#upPanel .uh b"));
    add("named", "upNote", document.getElementById("upNote"));
    document.querySelectorAll(".drawer .grp").forEach((g, i) => {
      add("grp", String(i), g);
      add("grpTitle", String(i), g.querySelector("h4"));
    });
    document.querySelectorAll(".drawer .rowl > .lbl").forEach((l, i) => add("rowLabel", String(i), l));
    add("named", "chain", document.querySelector(".chain"));
    add("named", "scNote", document.getElementById("scNote"));
    add("named", "xfer", document.getElementById("xfer").parentElement);
    add("named", "harm", document.getElementById("harm").parentElement);
    add("named", "charNote", document.getElementById("charNote"));
    document.querySelectorAll(".meter").forEach((m, i) => add("named", i ? "meter:out" : "meter:in", m));
    const screens = document.querySelectorAll(".screen");
    add("named", "history", screens[0]);
    add("named", "curve", screens[1]);
    add("named", "grbig", document.querySelector(".grbig"));
    for (const [k, sel] of [["deck", "#deck"], ["drawer", "#drawer"], ["head", ".head"], ["brand", ".brand"],
                            ["prevPreset", "#prevPreset"], ["presetLcd", "#presetLcd"], ["nextPreset", "#nextPreset"], ["abSeg", "#abSeg"],
                            ["abCopy", "#abCopy"], ["osLabel", ".oswrap .lbl"], ["bypassBtn", "#bypassBtn"], ["legend", ".legend"]])
      add("named", k, document.querySelector(sel));
    // The focus switch of the Tone Scope (built without a parameter).
    const scopeSeg = document.querySelectorAll(".drawer .grp")[2].querySelector(".seg");
    add("seg", "focus", scopeSeg, { n: scopeSeg.children.length, b: [...scopeSeg.children].map(r) });
    const pl = document.getElementById("plugin").getBoundingClientRect();
    return { width: Math.round(pl.width), height: Math.round(pl.height), items };
  });
  fs.writeFileSync(path.join(__dirname, "mockup-layout.json"), JSON.stringify(data, null, 1));
  console.log(`measured ${data.items.length} items, ${data.width}x${data.height}`);
  await browser.close();
})();
