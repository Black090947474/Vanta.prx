// Activation page for Kyas Hub: signs in with Discord, checks the KyasHub server, shows a code.
// Bindings: DB (D1, tables settings and activations), LIMITER. Settings: key_free, key_premium, key_mc
// (64 hex digits, the same as in the build), client_id, guild, owner, premium_role, invite.
const DAYS = 7, DEVICES = 2, KEEP_DAYS = 30, DAY = 86400000, API = "https://discord.com/api/v10";
const COOKIE = "__Host-kyas";

const esc = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
const page = (body, status = 200, headers = {}) => new Response(`<!doctype html><html lang="de"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Kyas Hub</title><style>
body{margin:0;min-height:100vh;display:grid;place-items:center;background:#14131a;color:#f2f0f7;font:17px/1.5 system-ui,sans-serif}
main{max-width:25rem;padding:1.5rem}h1{color:#e0529c;margin:0 0 1rem}p{margin:.7rem 0}small,.en{color:#a7a2b2}
input,button,.b{box-sizing:border-box;display:block;width:100%;padding:.8rem;margin:.7rem 0;border-radius:.5rem;font:inherit;text-align:center}
input{background:#25232e;color:inherit;border:1px solid #6d687a;font-size:1.3rem;letter-spacing:.08em}
button,.b{background:#5865f2;color:#fff;border:0;font-weight:600;text-decoration:none;cursor:pointer}
.code{font:700 1.7rem ui-monospace,monospace;background:#25232e;border-radius:.5rem;padding:1rem;text-align:center}
</style><main><h1>Kyas Hub</h1>${body}</main></html>`, { status, headers: {
  "content-type": "text/html; charset=utf-8", "cache-control": "no-store", "referrer-policy": "same-origin",
  "x-content-type-options": "nosniff", "x-frame-options": "DENY",
  "content-security-policy": "default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'; frame-ancestors 'none'", ...headers } });
const both = (de, en) => `<p>${de}</p><p class="en">${en}</p>`;
const problem = (de, en, extra = "", status = 400) =>
  page(both(de, en) + extra + `<a class="b" href="/">Zurück · Back</a>`, status, { "set-cookie": `${COOKIE}=; Path=/; Secure; HttpOnly; Max-Age=0` });

const b64 = (bytes) => btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=/g, "");
const random = () => b64(crypto.getRandomValues(new Uint8Array(32)));

export function parseDevice(text) {
  const m = /^([FPM])(\d{8})$/.exec(String(text ?? "").toUpperCase().replace(/[^A-Z0-9]/g, ""));
  return m && { edition: m[1], number: m[2] };
}

export async function makeCode(keyHex, edition, number, now) {
  const day = (Math.floor(now / DAY) + DAYS) & 0x3fff;
  const raw = Uint8Array.from(keyHex.match(/../g), (h) => parseInt(h, 16));
  const key = await crypto.subtle.importKey("raw", raw, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  const mac = new DataView(await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(`kyas1|${edition}|${number}|${day}`)));
  return (((BigInt(day) << 25n) | BigInt(mac.getUint32(0) >>> 7)).toString()).padStart(12, "0");
}

async function settings(env) {
  const { results } = await env.DB.prepare("SELECT k, v FROM settings").all();
  return Object.fromEntries(results.map((r) => [r.k, r.v]));
}

async function start(request, env, url) {
  if (request.headers.get("origin") !== url.origin) return problem("Bitte starte auf dieser Seite neu.", "Please start again on this page.");
  const device = parseDevice((await request.formData()).get("device"));
  if (!device) return problem("Die Konsolennummer stimmt nicht. Sie sieht aus wie <b>P 1234 5678</b> und steht im Menü unter Key.",
    "That console number is not right. It looks like <b>P 1234 5678</b> and is in the menu under Key.");
  const set = await settings(env);
  if (!set.client_id) return problem("Die Aktivierung ist noch nicht eingerichtet.", "Activation is not set up yet.", "", 503);
  const state = random(), verifier = random();
  const challenge = b64(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(verifier))));
  const to = new URL("https://discord.com/oauth2/authorize");
  to.search = new URLSearchParams({ response_type: "code", client_id: set.client_id, scope: "identify guilds.members.read",
    state, redirect_uri: url.origin + "/callback", code_challenge: challenge, code_challenge_method: "S256" });
  return new Response(null, { status: 303, headers: { location: to.href, "cache-control": "no-store",
    "set-cookie": `${COOKIE}=${state}.${verifier}.${device.edition}${device.number}; Path=/; Secure; HttpOnly; SameSite=Lax; Max-Age=600` } });
}

async function callback(request, env, url) {
  const cookie = new RegExp(`(?:^|; )${COOKIE}=([\\w-]+)\\.([\\w-]+)\\.([FPM]\\d{8})(?:;|$)`).exec(request.headers.get("cookie") ?? "");
  const code = url.searchParams.get("code");
  if (!cookie || !code || url.searchParams.get("state") !== cookie[1])
    return problem("Die Anmeldung wurde abgebrochen oder ist abgelaufen.", "The sign-in was cancelled or took too long.");
  const device = parseDevice(cookie[3]), set = await settings(env);
  const answer = await fetch(API + "/oauth2/token", { method: "POST", body: new URLSearchParams({ client_id: set.client_id,
    grant_type: "authorization_code", code, redirect_uri: url.origin + "/callback", code_verifier: cookie[2] }) });
  if (!answer.ok) {
    console.error("token", answer.status, (await answer.text()).slice(0, 200));
    return problem("Discord hat die Anmeldung nicht angenommen. Versuch es noch einmal.", "Discord did not accept the sign-in. Please try again.", "", 502);
  }
  const token = (await answer.json()).access_token, auth = { headers: { authorization: `Bearer ${token}` } };
  const member = await fetch(`${API}/users/@me/guilds/${set.guild}/member`, auth);
  const info = member.ok ? await member.json() : null;
  await fetch(API + "/oauth2/token/revoke", { method: "POST", body: new URLSearchParams({ client_id: set.client_id, token }) }).catch(() => {});
  if (member.status === 404 || member.status === 403)
    return problem("Du bist nicht auf dem KyasHub-Discord. Tritt bei und versuch es dann noch einmal.",
      "You are not on the KyasHub Discord. Join it, then try again.",
      set.invite ? `<a class="b" href="${esc(set.invite)}">KyasHub beitreten · Join KyasHub</a>` : "", 403);
  if (!info?.user?.id) return problem("Discord antwortet gerade nicht. Versuch es gleich noch einmal.", "Discord is not answering. Please try again soon.", "", 502);
  if (device.edition === "M" && !set.key_mc) return problem("Kyas MC ist noch nicht eingerichtet.", "Kyas MC is not set up yet.", "", 503);
  const user = info.user.id;
  const premium = user === set.owner || (!!set.premium_role && (info.roles ?? []).includes(set.premium_role));
  if (device.edition === "P" && !premium)
    return problem("Für Premium brauchst du die Premium-Rolle. Kauf es über ein Ticket oder nimm die Free-Version.",
      "Premium needs the Premium role. Buy it through a ticket or use the Free version.", "", 403);

  // One account activates two consoles at a time, counted separately for Minecraft (M); the check and the entry are one statement.
  const now = Date.now(), id = device.edition + device.number;
  const [, added] = await env.DB.batch([
    env.DB.prepare("DELETE FROM activations WHERE at < ?").bind(now - KEEP_DAYS * DAY),
    env.DB.prepare(`INSERT INTO activations (user, device, at) SELECT ?1, ?2, ?3 WHERE
      (SELECT count(*) FROM activations WHERE user = ?1 AND device <> ?2 AND (substr(device, 1, 1) = 'M') = (substr(?2, 1, 1) = 'M') AND at > ?4) < ?5
      ON CONFLICT (user, device) DO UPDATE SET at = excluded.at`).bind(user, id, now, now - DAYS * DAY, DEVICES),
  ]);
  if (!added.meta.changes)
    return problem(`Du hast schon ${DEVICES} Konsolen aktiviert. Eine wird nach ${DAYS} Tagen wieder frei.`,
      `You have already activated ${DEVICES} consoles. One becomes free after ${DAYS} days.`, "", 403);
  const text = await makeCode(device.edition === "M" ? set.key_mc : device.edition === "P" ? set.key_premium : set.key_free, device.edition, device.number, now);
  return page(both("Dein Code für diese Konsole:", "Your code for this console:") + `<p class="code">${text.match(/.{4}/g).join(" ")}</p>` +
    both(`Gib ihn im Menü (L3+R3) unter <b>Key</b> ein und drück X. Er gilt ${DAYS} Tage.`,
      `Enter it in the menu (L3+R3) under <b>Key</b> and press X. It works for ${DAYS} days.`), 200,
    { "set-cookie": `${COOKIE}=; Path=/; Secure; HttpOnly; Max-Age=0` });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url), route = request.method + " " + url.pathname;
    try {
      if (route === "GET /") return page(both("Gib die Nummer ein, die Kyas Hub oder Kyas MC im Menü unter <b>Key</b> zeigt.", "Type in the number Kyas Hub or Kyas MC shows in its menu under <b>Key</b>.") +
        `<form method="post" action="/start"><input name="device" aria-label="Konsolennummer" placeholder="P 1234 5678" maxlength="14" autocomplete="off" required>
        <button>Mit Discord anmelden · Sign in with Discord</button></form>
        <small>Du musst auf dem KyasHub-Discord sein. Gespeichert werden deine Discord-ID und die Konsolennummer. Nach ${KEEP_DAYS} Tagen ohne Aktivierung werden sie bei der nächsten Aktivierung gelöscht.
        <br>You need to be on the KyasHub Discord. Your Discord ID and the console number are stored. After ${KEEP_DAYS} days without activation they are deleted when the next activation happens.</small>`);
      if (route !== "POST /start" && route !== "GET /callback") return problem("Diese Seite gibt es nicht.", "There is no such page.", "", 404);
      const { success } = await env.LIMITER.limit({ key: request.headers.get("cf-connecting-ip") ?? "none" });
      if (!success) return problem("Zu viele Versuche. Warte eine Minute.", "Too many tries. Wait a minute.", "", 429);
      return await (route === "POST /start" ? start(request, env, url) : callback(request, env, url));
    } catch (e) {
      console.error(e);
      return problem("Da ist etwas schiefgegangen. Versuch es noch einmal.", "Something went wrong. Please try again.", "", 500);
    }
  },
};
