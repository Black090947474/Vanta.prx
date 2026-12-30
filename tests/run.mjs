// Site and plugin together: the page's own code function, and the sign-in with a fake Discord and database.
import { execFileSync } from "node:child_process";
import { DatabaseSync } from "node:sqlite";
import assert from "node:assert";
import { copyFileSync } from "node:fs";
copyFileSync("cloudflare/activate.js", "build/activate.mjs");
const { default: site, makeCode, parseDevice } = await import("../build/activate.mjs");
const KEY = "7".padStart(64, "0"), T = 1798635600000;

const number = execFileSync("build/test").toString().split("\n")[0].replace(/[M ]/g, "");
const code = await makeCode(KEY, "M", number, T);
console.log(execFileSync("build/test", [code]).toString().trim().split("\n").at(-1));
assert.deepEqual(parseDevice("m 1234 5678"), { edition: "M", number: "12345678" });
assert(!parseDevice("X 1234 5678"));

const db = new DatabaseSync(":memory:");
db.exec("CREATE TABLE settings (k TEXT PRIMARY KEY, v TEXT NOT NULL); CREATE TABLE activations (user TEXT NOT NULL, device TEXT NOT NULL, at INTEGER NOT NULL, PRIMARY KEY (user, device))");
for (const [k, v] of Object.entries({ key_free: "1".repeat(64), key_premium: "2".repeat(64), key_mc: KEY, client_id: "1", guild: "g", owner: "o", premium_role: "r", invite: "https://discord.gg/x" }))
  db.prepare("INSERT INTO settings VALUES (?, ?)").run(k, v);
// D1 lets ?1 be used several times with positional bind, like SQLite itself
const stmt = (sql, a = []) => ({ bind: (...b) => stmt(sql, b), all: async () => ({ results: db.prepare(sql).all(...a) }), run: () => ({ meta: { changes: Number(db.prepare(sql).run(...a).changes) } }) });
const env = { DB: { prepare: (s) => stmt(s), batch: async (l) => l.map((s) => s.run()) }, LIMITER: { limit: async () => ({ success: true }) } };
let member = { status: 200, body: { user: { id: "u1" }, roles: [] } };
globalThis.fetch = async (u) => String(u).endsWith("/member") ? new Response(JSON.stringify(member.body), { status: member.status }) : Response.json({ access_token: "t" });
const U = "https://site.test";
async function login(device) {
  const r = await site.fetch(new Request(U + "/start", { method: "POST", headers: { origin: U, "content-type": "application/x-www-form-urlencoded" }, body: "device=" + encodeURIComponent(device) }), env);
  if (r.status !== 303) return r;
  const cookie = r.headers.get("set-cookie").split(";")[0], state = new URL(r.headers.get("location")).searchParams.get("state");
  return site.fetch(new Request(`${U}/callback?code=c&state=${state}`, { headers: { cookie } }), env);
}
const page = async (d) => { const r = await login(d); return [r.status, await r.text()]; };
let [s, t] = await page("M " + number);
assert.equal(s, 200);
assert.equal(/class="code">([\d ]+)</.exec(t)[1].replace(/ /g, ""), await makeCode(KEY, "M", number, Date.now()));
assert.equal((await page("M 00000002"))[0], 200);
assert.equal((await page("M 00000003"))[0], 403);           // third Minecraft console
assert.equal((await page("F 00000001"))[0], 200);           // Rocket League counts on its own, as before
assert.equal((await page("F 00000002"))[0], 200);
assert.equal((await page("F 00000003"))[0], 403);
assert.equal((await page("P 00000001"))[0], 403);           // still needs the role
member = { status: 404, body: {} };
[s, t] = await page("M 11112222");
assert.equal(s, 403); assert(t.includes("discord.gg/x"));  // not on the server
console.log("activation page: all checks passed");
