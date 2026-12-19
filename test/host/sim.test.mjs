// The remote's client against two real RelayControl simulators: `make -C test/host sim`.
// They run with throwaway state and a throwaway password, on instances 47 and 48.
import { test, before, after } from "node:test";
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { randomBytes } from "node:crypto";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { once } from "node:events";

const SIM = join(process.env.RELAYCONTROL, "sim", "src", "index.js");
const REMOTE = process.env.RC_REMOTE;
const state = mkdtempSync(join(tmpdir(), "rcremote-"));
const password = randomBytes(12).toString("hex");
const sims = [{ instance: 47, name: "Left Door" }, { instance: 48, name: "Right Door" }];

async function start(s) {
    s.host = `127.0.0.1:${8080 + s.instance}`;
    s.proc = spawn(process.execPath, [SIM, "--instance", String(s.instance), "--no-homekit", "--no-matter", "--name", s.name, "--travel", "3"],
        { env: { ...process.env, RC_SIM_STATE: state }, stdio: ["ignore", "pipe", "pipe"] });
    let out = "";
    await new Promise((resolve, reject) => {
        const t = setTimeout(() => reject(new Error(`simulator didn't start:\n${out}`)), 10000);
        const on = d => { out += d; if (out.includes("Configuration page")) { clearTimeout(t); resolve(); } };
        s.proc.stdout.on("data", on);
        s.proc.stderr.on("data", on);
        s.proc.on("exit", c => reject(new Error(`simulator exited ${c}:\n${out}`)));
    });
}

async function stop(s) {
    if (s.proc.exitCode !== null) return;
    const gone = once(s.proc, "exit");
    s.proc.kill();
    await gone;
}

async function admin(s, path, body) {
    const headers = { "Content-Type": "application/json", ...(s.cookie && { Cookie: s.cookie, "X-CSRF-Token": s.csrf }) };
    const r = await fetch(`http://${s.host}${path}`, { method: "POST", headers, body: JSON.stringify(body) });
    const json = await r.json();
    assert.equal(r.status, 200, `${path}: ${JSON.stringify(json)}`);
    if (r.headers.get("set-cookie")) {
        s.cookie = r.headers.get("set-cookie").split(";")[0];
        s.csrf = json.csrf;
    }
    return json;
}

// Runs the client; returns its lines. At each "pause" calls the next of `between`.
async function remote(s, args, { code = s.code, host = s.host, between = [] } = {}) {
    const p = spawn(REMOTE, [host, ...args], { env: { ...process.env, RC_REMOTE_CODE: code }, stdio: ["pipe", "pipe", "inherit"] });
    const lines = [];
    let buf = "", chain = Promise.resolve();
    p.stdout.on("data", d => {
        buf += d;
        for (let i; (i = buf.indexOf("\n")) >= 0; buf = buf.slice(i + 1)) {
            const line = buf.slice(0, i).trim();
            if (line !== "paused") lines.push(line);
            else chain = chain.then(between.shift()).then(() => p.stdin.write("\n"));
        }
    });
    await once(p, "close");
    await chain;
    return lines;
}

const until = async (s, want) => {
    for (let i = 0; i < 60; i++) {
        const [line] = await remote(s, ["status"]);
        if (want.test(line)) return line;
        await new Promise(r => setTimeout(r, 100));
    }
    assert.fail(`never ${want}`);
};

before(async () => {
    await Promise.all(sims.map(start));
    for (const s of sims) {
        await admin(s, "/api/setup", { password });
        const r = await admin(s, "/api/remotes/add", { name: "Door Remote" });
        s.code = r.code;
        s.id = r.id;
    }
});

after(async () => {
    await Promise.all(sims.map(stop));
    rmSync(state, { recursive: true, force: true });
});

test("reads both doors, each with its own key", async () => {
    for (const s of sims) assert.deepEqual(await remote(s, ["status"]), [`status ok closed 0 enabled "${s.name}"`]);
    assert.match((await remote(sims[0], ["status"], { code: sims[1].code }))[0], /^status key-rejected/);
});

test("opens, stops and closes one door and leaves the other alone", async () => {
    const [a, b] = sims;
    let r = await remote(a, ["open", "status"]);
    assert.equal(r[0], "open ok");
    assert.match(r[1], /^status ok opening /);
    r = await remote(a, ["stop", "status"]);
    assert.equal(r[0], "stop ok");
    assert.match(r[1], /^status ok stopped /);
    assert.deepEqual((await remote(a, ["close"])), ["close ok"]);
    await until(a, /ok closed 0 /);
    assert.match((await remote(b, ["status"]))[0], /ok closed 0 /);
});

test("carries on by itself when a controller restarts", async () => {
    const a = sims[0];
    const r = await remote(a, ["status", "pause", "status", "open", "status"], { between: [async () => { await stop(a); await start(a); }] });
    assert.match(r[0], /^status ok closed/);
    assert.match(r[1], /^status ok closed/);
    assert.equal(r[2], "open ok");
    assert.match(r[3], /^status ok opening/);
});

test("says so when a controller is off, and the other still works", async () => {
    const [a, b] = sims;
    const r = await remote(b, ["status", "pause", "status", "open"], { between: [() => stop(b)] });
    assert.match(r[0], /^status ok/);
    assert.match(r[1], /^status unreachable/);
    assert.match(r[2], /^open unreachable/);
    assert.match((await remote(a, ["status"]))[0], /^status ok/);
    await start(b);
    assert.match((await remote(b, ["status"]))[0], /^status ok closed/);   // the failed open never reached it
});

test("a removed key stops working", async () => {
    const b = sims[1];
    b.cookie = undefined;
    await admin(b, "/api/login", { password });
    const r = await remote(b, ["status", "pause", "open", "status"], { between: [() => admin(b, "/api/remotes/remove", { id: b.id })] });
    assert.match(r[0], /^status ok/);
    assert.match(r[1], /^open key-rejected/);
    assert.match(r[2], /^status key-rejected/);
});
