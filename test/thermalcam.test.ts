// The mod on the PC, with recorded frames for a camera. The recordings show a room and are not in this repository:
// THERMAL_SAMPLES names the folder with 96x200-10frames.yuyv.
// Run: from a tinkerglass checkout with this mod in mods-external/thermalcam:
//   THERMAL_SAMPLES=... tsx --test mods-external/thermalcam/test/thermalcam.test.ts
// THERMAL_DUMP=<folder> keeps the screens as pictures.
import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

const { after, before, test } = linuxC;
const REPO = process.cwd(), MOD = resolve(REPO, "mods-external/thermalcam"), TMP = tmpDir("thermalcam-");
const REC = process.env.THERMAL_SAMPLES ? join(process.env.THERMAL_SAMPLES, "96x200-10frames.yuyv") : "";
const skip = REC && existsSync(REC) ? false : "THERMAL_SAMPLES is not set";
const ui = join(REPO, "device/lib/ui"), kit = join(MOD, "toolkit"), common = join(REPO, "device/runtime/common");

before(() => {
  const cc = (...a: string[]) => execFileSync("cc", ["-O2", "-Wall", "-Wextra", "-Werror", "-Wno-format-truncation", "-std=gnu11", "-DTG_HOST",
    ...[join(REPO, "device/sdk"), common, kit].flatMap((d) => ["-I", d]), ...a], { stdio: "inherit" });
  cc("-fsanitize=address,undefined", "-o", join(TMP, "unit"), join(MOD, "test/thermal_test.c"), join(MOD, "view/thermal.c"), join(MOD, "view/camera.c"), "-lm", "-lpthread");
  for (const [name, ...flags] of [["view"], ["view-sleepy", "-DWAIT_AWAKE_MS=1500"]])
    cc("-o", join(TMP, name), ...flags, ...["main.c", "camera.c", "thermal.c"].map((f) => join(MOD, "view", f)),
      join(kit, "ui.c"), join(kit, "draw.c"), join(kit, "tgc.c"), "-lm", "-lpthread");
  cc("-shared", "-fPIC", "-o", join(TMP, "libsysmode.so"), join(MOD, "test/sysmode.c"));
  cc("-rdynamic", "-o", join(TMP, "hook"), join(MOD, "test/hook_driver.c"), join(MOD, "ui/hook.c"), join(MOD, "ui/record.c"),
    "-Wl,--no-as-needed", join(TMP, "libsysmode.so"), "-ldl", "-lpthread");
});
after(() => rmSync(TMP, { recursive: true, force: true }));

test("frames, readings, palettes, and the camera's node among others", { skip }, () => {
  const sys = join(TMP, "sys"), v4l = join(sys, "class");
  for (const d of ["uvcvideo", "vdev"]) mkdirSync(join(sys, "drivers", d), { recursive: true });
  const node = (id: number, driver: string, index: string, usb: string) => {
    const dev = join(sys, `usb${id}`), itf = join(dev, "itf"), n = join(v4l, `video${id}`);
    for (const d of [itf, n]) mkdirSync(d, { recursive: true });
    symlinkSync(join(sys, "drivers", driver), join(itf, "driver"));
    symlinkSync(itf, join(n, "device"));
    writeFileSync(join(n, "index"), `${index}\n`);
    writeFileSync(join(dev, "idVendor"), `${usb.split(":")[0]}\n`);
    writeFileSync(join(dev, "idProduct"), `${usb.split(":")[1]}\n`);
  };
  node(1, "vdev", "0", "2bdf:0102");      // the goggles' own
  node(19, "uvcvideo", "0", "046d:082d"); // another webcam
  node(20, "uvcvideo", "1", "2bdf:0102"); // the camera's second node
  node(21, "uvcvideo", "0", "2bdf:0102");
  assert.match(execFileSync(join(TMP, "unit"), [REC, v4l], { encoding: "utf8" }), /^ok/);
});

/** Runs the view; each key after its wait (ms). */
async function view(name: string, keys: [number, string][], play = REC, act: Record<string, (run: string) => void> = {}, conf0 = "", dump = process.env.THERMAL_DUMP, bin = "view") {
  const current = join(TMP, `${name}-current`), config = JSON.parse(readFileSync(join(MOD, "mod.json"), "utf8")).config;
  mkdirSync(current, { recursive: true });
  writeFileSync(join(current, "settings"), Object.entries<any>(config).map(([k, c]) =>      // as the installer writes it
    [c.type, "zoladkow_thermalcam", k, c.type === "bool" ? Number(c.default) : c.default, c.label, ...(c.options ? [c.options.join("|")] : [])].join("\t") +
    `\nlive\tzoladkow_thermalcam\t${k}\n`).join(""));
  const root = join(TMP, name), tg = join(root, "data/tinkerglass"), run = join(tg, "run/zoladkow_thermalcam");
  for (const d of [run, join(tg, "run/display"), join(tg, "log"), join(tg, "config")]) mkdirSync(d, { recursive: true });
  if (conf0) writeFileSync(join(tg, "config/zoladkow_thermalcam.conf"), conf0);
  if (dump) mkdirSync(dump, { recursive: true });
  const p = spawn(join(TMP, bin), [], { stdio: ["pipe", "inherit", "inherit"], env: { ...process.env, TG_ROOT: root, TG_CURRENT_DIR: current, TG_RUN_DIR: run,
    THERMAL_PLAY: play, TG_UI_KEYS: "-", TG_UI_FONTS: join(ui, "font"), TG_UI_DUMP: dump ? join(dump, `${name}-%03d.ppm`) : "" } });
  const exit = once(p, "exit");
  let status = "";
  for (const [ms, key] of keys) { await sleep(ms); status = readFileSync(join(run, "status"), "utf8"); if (act[key]) act[key](run); else p.stdin.write(`${key}\n`); }
  assert.equal((await exit)[0], 0);
  const conf = join(tg, "config/zoladkow_thermalcam.conf");
  return { status, conf: existsSync(conf) ? readFileSync(conf, "utf8") : "", log: readdirSync(join(tg, "log")).map((f) => readFileSync(join(tg, "log", f), "utf8")).join("") };
}

test("shows the camera; the panel opens and changes settings", { skip }, async () => {
  const keys: [number, string][] = [[700, "RIGHT"], [100, "RIGHT"], [300, "OK"], [200, "RIGHT"], [100, "OK"], [100, "RIGHT"], [100, "OK"], [100, "OK"], [300, "BACK"], [300, "BACK"]];
  const { status, log, conf } = await view("live", keys);
  assert.match(status, /^pid=\d+\nstart=\d+\ntone=green\nvalue=Live\n/);
  assert.match(log, /camera streaming/);
  assert.doesNotMatch(log, /not a frame|camera gone|not saved/);
  /* Right twice: Ironbow; then the range (not kept) and Stretch. The rest as mod.json has it */
  for (const line of ["palette=Ironbow", "view=Stretch", "smooth=1", "rotate=0", "mirror=0", "markers=Slow", "unit=Celsius"]) assert.match(conf, new RegExp(`^${line}$`, "m"));
  await view("live", [[700, "BACK"]]);     // starts with them: see its pictures
});

test("a marker that moves along the picture's edges leaves no trail beside it", { skip }, async () => {
  const one = readFileSync(REC).subarray(0, 96 * 200 * 2), play = join(TMP, "edges.yuyv"), dump = join(TMP, "edges-dump");
  const at = (row: number) => {           // the hottest place at the left edge, the coldest at the right
    const f = Buffer.from(one);
    for (let y = row; y < row + 6; y++) for (let x = 0; x < 3; x++) { f.writeUInt16LE(7000, (y * 96 + x) * 2); f.writeUInt16LE(4000, (y * 96 + 95 - x) * 2); }
    return f;
  };
  writeFileSync(play, Buffer.concat([20, 70].flatMap((row) => Array(20).fill(at(row)))));
  await view("edges", [[2300, "BACK"]], play, {}, "markers=Fast\n", dump);
  const seen = { left: new Set<number>(), right: new Set<number>() };
  for (const f of readdirSync(dump).filter((f) => f.startsWith("edges-")).sort()) {
    const b = readFileSync(join(dump, f)), px = b.subarray(b.length - 1920 * 1080 * 3);
    for (const [side, x] of [["left", 419], ["right", 1500]] as const) {     // beside the picture, where the crosses' arms reach
      const rows: number[] = [];
      for (let y = 64; y < 1080; y++) if (px[(y * 1920 + x) * 3 + (side === "left" ? 0 : 2)] > 100) rows.push(y);
      if (!rows.length) continue;
      seen[side].add(Math.round(rows[0] / 200));
      assert.ok(rows.at(-1)! - rows[0] < 60, `${f}, ${side}: from ${rows[0]} to ${rows.at(-1)}`);
    }
  }
  assert.ok(seen.left.size > 1 && seen.right.size > 1, "the markers moved");
});

test("without a camera it says so and stays", { skip }, async () => {
  const { status } = await view("none", [[700, "OK"], [300, "BACK"]], "");
  assert.match(status, /tone=amber\nvalue=Waiting\n/);
});

test("a camera that opens but gives no picture lets the goggles sleep too", async () => {
  const play = join(TMP, "broken.yuyv"), seen: string[] = [];
  writeFileSync(play, Buffer.alloc(96 * 200 * 2 * 4));
  const look = (run: string) => seen.push(readFileSync(join(run, "status"), "utf8").match(/^tone=(.*)$/m)![1]);
  const { log } = await view("broken", [[700, "a"], [4000, "b"], [100, "BACK"]], play, { a: look, b: look }, "", undefined, "view-sleepy");
  assert.deepEqual(seen, ["amber", "grey"]);
  assert.match(log, /not a frame/);
  assert.ok(log.match(/camera streaming/g)!.length > 1, "it was opened again meanwhile");
});

test("the view closes by itself when an aircraft connects", async () => {
  const fly = (run: string) => writeFileSync(join(run, "aircraft"), "1");
  const { log } = await view("aircraft", [[700, "fly"]], "", { fly });
  assert.match(log, /closing: an aircraft is connected/);
});

test("the hook says when an aircraft connects, only while the view lives", async () => {
  await recorder("", async (h) => {
    const air = () => existsSync(join(h.run, "aircraft")) ? readFileSync(join(h.run, "aircraft"), "utf8")[0] : "";
    const until = async (want: string) => { for (let i = 0; i < 40 && air() !== want; i++) await sleep(100); assert.equal(air(), want); };
    await sleep(600);
    assert.equal(air(), "");
    writeFileSync(join(h.run, "drone"), ""); await until("1");
    h.kill(); await until("0");
  });
});

test("DJI's picture starts only after the view is gone, which is killed if it hangs; other events do not wait", async () => {
  const one = async (name: string, script: string, event: string) => {
    const run = join(TMP, `event-${name}`);
    mkdirSync(run, { recursive: true });
    const p = spawn(join(TMP, "hook"), [run], { stdio: ["ignore", "pipe", "inherit"] });
    let out = "", viewer: ReturnType<typeof spawn> | undefined, gone = 0, sent = 0;
    p.stdout.on("data", (d) => { out += d; if (!sent && out.includes("event ")) sent = performance.now(); });
    try {
      while (!out.includes("init")) await sleep(20);
      if (script) {
        viewer = spawn("sh", ["-c", script], { cwd: run });
        viewer.on("exit", () => { gone = performance.now(); });
        writeFileSync(join(run, "status"), `pid=${viewer.pid}\ntone=amber\nvalue=Opening\n`);
      }
      const t0 = performance.now();
      writeFileSync(join(run, "event"), event);
      for (let i = 0; i < 200 && !out.includes("sent "); i++) await sleep(20);
      assert.match(out, new RegExp(`event 7168 0 3 10 ${event}\nsent 7\n`));
      const alive = !!viewer && viewer.exitCode === null && viewer.signalCode === null;
      if (viewer && !alive) {           // the next view is not told to close
        const air = () => readFileSync(join(run, "aircraft"), "utf8");
        for (let i = 0; i < 40 && air() !== "0"; i++) await sleep(50);
        assert.equal(air(), "0");
      }
      return { ms: sent - t0, after: sent - gone, alive, signal: viewer?.signalCode };
    } finally { viewer?.kill("SIGKILL"); p.kill("SIGKILL"); }
  };
  const [closes, hangs, none, stop] = await Promise.all([
    one("closes", 'until [ "$(cat aircraft 2>/dev/null)" = 1 ]; do sleep 0.02; done; sleep 0.4', "start_sdr"),
    one("hangs", "exec sleep 60", "start_sdr"), one("none", "", "start_sdr"), one("stop", "exec sleep 60", "stop_sdr")]);
  assert.ok(closes.ms >= 400 && closes.ms < 1400 && closes.after > -50 && !closes.signal, JSON.stringify(closes));
  assert.ok(hangs.ms >= 1450 && hangs.ms < 2300 && hangs.signal === "SIGKILL", JSON.stringify(hangs));
  assert.ok(none.ms < 300, JSON.stringify(none));
  assert.ok(stop.ms < 300 && stop.alive, JSON.stringify(stop));
});

test("the goggles are kept awake while the view lives, not after it was killed, nor by a stale reason", async () => {
  const run = join(TMP, "awake");
  mkdirSync(run, { recursive: true });
  writeFileSync(join(run, "status"), "tone=red\nvalue=Did not open\n");
  const viewer = spawn("sleep", ["60"]), p = spawn(join(TMP, "hook"), [run], { stdio: ["ignore", "pipe", "inherit"] });
  let out = "";
  p.stdout.on("data", (d) => { out += d; });
  const until = async (want: string) => { for (let i = 0; i < 60 && out !== want; i++) await sleep(100); assert.equal(out, want); };
  try {
    await sleep(1500);
    assert.equal(out, "init\n1\n");
    assert.equal(existsSync(join(run, "status")), false);
    writeFileSync(join(run, "status"), `pid=${viewer.pid}\ntone=green\nvalue=Live\n`);
    await until("init\n1\n3\n");
    viewer.kill("SIGKILL");
    await until("init\n1\n3\n0\n");
  } finally { viewer.kill("SIGKILL"); p.kill("SIGKILL"); }
});

test("Video asks DJI's recorder, shows that it runs, and says why not", { skip }, async () => {
  const seen: string[] = [];
  const want = (run: string) => seen.push(readFileSync(join(run, "rec-want"), "utf8"));
  const say = (s: string) => (run: string) => { want(run); writeFileSync(join(run, "rec-state"), s); };
  const up = Number(readFileSync("/proc/uptime", "utf8").split(" ")[0]) * 1000;
  const { log } = await view("record", [[700, "OK"], [100, "LEFT"], [100, "UP"], [100, "want"], [100, "OK"], [300, "run"], [600, "OK"], [100, "OK"], [300, "idle"],
    [200, "OK"], [300, "fail"], [700, "want"], [300, "BACK"]], REC,
    { want, run: say(`recording ${Math.round(up - 65000)}`), idle: say("idle"), fail: say("failed") }, "unit=Fahrenheit\nview=Stretch\n");
  assert.deepEqual(seen, ["0", "1", "0", "1", "0"]);      // Up does nothing; OK, OK; OK, then given up
  assert.doesNotMatch(log, /cannot ask/);
});

let runs = 0;
/** The hook with a viewer; `steps` get what the recorder's file says. Returns the changes of the recorder. */
async function recorder(how: string, steps: (h: { want(s: string): void; state(re: RegExp): Promise<void>; run: string; kill(): void }) => Promise<void>) {
  const run = join(TMP, `rec-${how}${runs++}`);
  mkdirSync(run, { recursive: true });
  const viewer = spawn("sleep", ["60"]), p = spawn(join(TMP, "hook"), [run, how], { stdio: ["ignore", "pipe", "inherit"] });
  let out = "", last = "";
  p.stdout.on("data", (d) => { out += d; });
  const until = async (ok: () => boolean, what: string) => { for (let i = 0; i < 120 && !ok(); i++) await sleep(100); assert.ok(ok(), `${what}: ${last}\n${out}`); };
  const state = (re: RegExp) => until(() => { const f = join(run, "rec-state"); last = existsSync(f) ? readFileSync(f, "utf8") : ""; return re.test(last); }, String(re));
  try {
    await state(/^idle$/);
    writeFileSync(join(run, "status"), `pid=${viewer.pid}\ntone=green\nvalue=Live\n`);
    await steps({ run, state, want: (s) => writeFileSync(join(run, "rec-want"), s), kill: () => { viewer.kill("SIGKILL"); } });
    await sleep(1800);
    return out.split("\n").filter((l) => l.startsWith("rec "));
  } finally { viewer.kill("SIGKILL"); p.kill("SIGKILL"); }
}
const LENT = "60000/1001 1", BACK = "rec 1 50/1 0";

test("a recording runs at the panel's rate and gives DJI's settings back; it ends with the view", async () => {
  const l = await recorder("", async (h) => {
    h.want("1"); await h.state(/^recording \d+$/);
    h.want("0"); await h.state(/^idle$/); await sleep(1800);
    h.want("1"); await h.state(/^recording \d+$/);
    h.kill(); await h.state(/^idle$/);
  });
  assert.equal(l[0], BACK);
  assert.equal(l.at(-1), BACK);
  assert.equal(l.filter((x) => x === `rec 3 ${LENT}`).length, 2);
  assert.equal(l.filter((x) => x === BACK).length, 3);
});

test("a full card ends it once, without starting again", async () => {
  const l = await recorder("", async (h) => {
    h.want("1"); await h.state(/^recording/);
    writeFileSync(join(h.run, "full"), ""); await h.state(/^ended$/); await sleep(1000);
    h.want("0"); await h.state(/^idle$/);
  });
  assert.equal(l.filter((x) => x.startsWith("rec 3")).length, 1);
  assert.equal(l.at(-1), BACK);
});

test("a recorder that refuses or never begins is reported and left as it was; a busy one is not touched", async () => {
  const one = (how: string, state: RegExp) => recorder(how, async (h) => { h.want("1"); await h.state(state); h.want("0"); await h.state(/^idle$/); });
  const [refuse, never, busy] = await Promise.all([one("refuse", /^failed$/), one("never", /^failed$/), one("busy", /^busy$/)]);
  assert.equal(refuse.at(-1), BACK);
  assert.equal(never.at(-1), BACK);
  assert.deepEqual(busy, ["rec 3 50/1 0"]);
});

test("a start that shows after it was given up is stopped, and one the UI never ran is called off", async () => {
  const one = (how: string) => recorder(how, async (h) => { h.want("1"); await h.state(/^failed$/); h.want("0"); await sleep(8000); await h.state(/^idle$/); });
  const [late, stuck] = await Promise.all([one("late"), one("stuck")]);
  assert.equal(late.filter((x) => x.startsWith("rec 3")).length, 1);
  assert.equal(late.at(-1), BACK);
  assert.equal(stuck.filter((x) => /^rec [23]/.test(x)).length, 0);
  assert.equal(stuck.at(-1), BACK);
});
