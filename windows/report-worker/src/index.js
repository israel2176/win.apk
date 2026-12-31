// "Report a problem" for people with no GitHub account: the launcher posts a report, a GitHub App opens the issue.
//
//   POST /report  {"app", "package", "appVersion", "winapk", "windows", "graphics", "what", "log"}, all strings
//   201 {"url", "number"}                     a new issue
//   200 {"url", "number", "duplicate": true}  the same failure is open already; what the user wrote is added to it
//   4xx / 5xx {"error"}                       nothing was opened
//
// The address is in a public program, so anyone can post here. Therefore: the sender chooses no part of the issue's
// structure; every text they send is in a code block, where it makes no link, picture or mention, and the title,
// which has none, has the characters that make them replaced; and a sender, an hour and a day have a limit. The
// sender's address (an IPv6 address's network) is kept only as a keyed hash, for that day's count, and never in the
// issue.

const MAX_REQUEST = 100_000; // bytes
const FIELDS = { app: 100, package: 200, appVersion: 60, winapk: 40, windows: 100, graphics: 150, what: 2000, log: 40_000 };
const PER_SENDER = 5; // a day
const PER_DAY = 100; // from everyone
const PER_HOUR = 20; // from everyone: one burst does not use the day up
const REMEMBER_DAYS = 60; // which issue a failure has

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.pathname !== "/report") return reply(404, { error: "not found" });
    if (request.method !== "POST") return reply(405, { error: "POST only" });
    // A web page cannot send this type to another site without a preflight, which gets no answer here.
    if (!(request.headers.get("content-type") || "").startsWith("application/json"))
      return reply(415, { error: "JSON only" });
    if (!env.GITHUB_APP_ID || !env.GITHUB_APP_KEY) return reply(503, { error: "not set up" });
    if (Number(request.headers.get("content-length") || 0) > MAX_REQUEST) return reply(413, { error: "too long" });
    const text = await bodyText(request, MAX_REQUEST);
    if (text === null) return reply(413, { error: "too long" });
    const report = parseReport(text);
    if (!report) return reply(400, { error: "not a report" });

    const sender = await keyedHash(env.GITHUB_APP_KEY, senderOf(request.headers.get("cf-connecting-ip") || ""));
    const taken = await limits(env, { op: "take", sender });
    if (!taken.ok) {
      return taken.retry
        ? reply(429, { error: "too many reports this hour" }, { "retry-after": String(taken.retry) })
        : reply(429, { error: "too many reports today" });
    }
    try {
      return await openIssue(env, report);
    } catch (e) {
      console.error(String(e));
      return reply(502, { error: "GitHub did not take the report" });
    }
  },
};

function reply(status, body, headers = {}) {
  return new Response(JSON.stringify(body), { status, headers: { "content-type": "application/json", ...headers } });
}

// Who a sender's limit counts: an IPv4 address, or the /64 of an IPv6 one, since a network that gives IPv6 gives each
// customer at least that many addresses to choose from.
export function senderOf(ip) {
  const v4 = /^(?:::ffff:)?(\d+\.\d+\.\d+\.\d+)$/i.exec(ip);
  if (v4) return v4[1];
  if (!ip.includes(":")) return ip;
  const [head, tail] = ip.split("%")[0].toLowerCase().split("::");
  const groups = head ? head.split(":") : [];
  if (tail !== undefined) {
    const last = tail ? tail.split(":") : [];
    groups.push(...Array(Math.max(0, 8 - groups.length - last.length)).fill("0"), ...last);
  }
  return groups.slice(0, 4).map((g) => g.replace(/^0+(?=.)/, "")).join(":") + "::/64";
}

// The request's text, or null once it is more than `max` bytes. Read piece by piece and given up at the limit: a
// request need not say its length, or say it truly, and its whole body is not held to find out.
async function bodyText(request, max) {
  if (!request.body) return "";
  const reader = request.body.getReader();
  const pieces = [];
  let size = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    size += value.byteLength;
    if (size > max) {
      await reader.cancel();
      return null;
    }
    pieces.push(value);
  }
  const all = new Uint8Array(size);
  let at = 0;
  for (const piece of pieces) {
    all.set(piece, at);
    at += piece.byteLength;
  }
  return new TextDecoder().decode(all);
}

// The report's fields, cleaned and cut to their lengths; null when it is none.
export function parseReport(text) {
  let raw;
  try {
    raw = JSON.parse(text);
  } catch {
    return null;
  }
  if (!raw || typeof raw !== "object") return null;
  const r = {};
  for (const [name, max] of Object.entries(FIELDS)) {
    const v = raw[name] ?? "";
    if (typeof v !== "string") return null;
    const many = name === "what" || name === "log";
    // No control characters, and none that change the direction or the look of the text around them.
    const clean = v
      .replace(/\r\n?/g, "\n")
      .replace(many ? /[\u0000-\u0008\u000b-\u001f\u007f\u202a-\u202e\u2066-\u2069]/g : /[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/g, "");
    r[name] = [...clean].slice(0, max).join("").trim();
  }
  return r.app && r.winapk && (r.what || r.log) ? r : null;
}

// Text in a code block it cannot end: the fence is longer than any run of backticks in it.
export function fenced(text) {
  const longest = Math.max(2, ...(text.match(/`+/g) || []).map((s) => s.length));
  const fence = "`".repeat(longest + 1);
  return `${fence}text\n${text}\n${fence}`;
}

// The line that says what failed, without what differs between two runs (addresses, numbers); "" with no such line.
export function failure(log) {
  const lines = log.split("\n");
  const at = lines.findIndex((l) => /FATAL EXCEPTION|\[win\.apk\] crash:|Fatal signal|Abort message|INSTALL_FAILED/.test(l));
  if (at < 0) return "";
  // The exception is on a line after "FATAL EXCEPTION: main" and "Process: ...".
  const line = /FATAL EXCEPTION/.test(lines[at])
    ? lines.slice(at + 1, at + 6).find((l) => /(Exception|Error)\b/.test(l)) || lines[at]
    : lines[at];
  return line.replace(/0x[0-9a-f]+|[0-9a-f]{8,}|\d+/gi, "#").trim();
}

// A title's text with nothing GitHub, or a mail or chat program that shows the title, makes more than text of: no
// mention, issue reference, link, picture, code or HTML. The look-alike characters keep it readable.
export function plainTitle(text) {
  return text
    .replace(/@/g, "\uff20")
    .replace(/#(?=\d)/g, "\uff03")
    .replace(/`/g, "'")
    .replace(/\[/g, "(")
    .replace(/\]/g, ")")
    .replace(/</g, "\u2039")
    .replace(/>/g, "\u203a")
    .replace(/:\/\//g, ": //")
    .replace(/\bwww\./gi, "www ");
}

// The issue, with the headings of .github/ISSUE_TEMPLATE/app_problem.yml.
export function issueOf(r, sameAs) {
  const app = r.app + (r.appVersion ? ` ${r.appVersion}` : "");
  const failed = failure(r.log);
  const summary = (r.what.split("\n")[0] || failed || "a problem").slice(0, 120);
  const facts = [
    `App: ${app}${r.package ? ` (${r.package})` : ""}`,
    `Win.apk: ${r.winapk}`,
    r.windows && `Windows: ${r.windows}`,
    r.graphics && `Graphics: ${r.graphics}`,
  ].filter(Boolean);
  let body = `### What happens\n\n${fenced((r.what ? r.what + "\n\n" : "") + facts.join("\n"))}\n\n`;
  body += `### Error lines from the log\n\n${r.log ? fenced(r.log) : "_No response_"}\n\n`;
  if (sameAs) body += `The same failure as #${sameAs}, which is closed.\n\n`;
  body += "---\n_Sent from Win.apk by someone who may have no GitHub account: they do not see replies here._";
  return { title: plainTitle(`${app}: ${summary}`), body, labels: ["app"] };
}

async function openIssue(env, r) {
  const failed = failure(r.log);
  const key = failed && (await sha256(JSON.stringify([r.package || r.app, r.appVersion, r.winapk, failed])));
  let known = key ? (await limits(env, { op: "find", key })).number : 0;
  const token = await installationToken(env);
  const issues = `/repos/${env.GITHUB_REPO}/issues`;
  if (known) {
    // An issue that was deleted (410) or moved to another repository (404, or that repository's issue where this
    // token may read it) is no longer this failure's: the report opens a new one, which is remembered in its place.
    const old = await github(token, "GET", `${issues}/${known}`).catch((e) => {
      if (e.status !== 404 && e.status !== 410) throw e;
      return null;
    });
    const here = `/repos/${env.GITHUB_REPO}`.toLowerCase();
    if (!old || (old.repository_url && !old.repository_url.toLowerCase().endsWith(here))) {
      known = 0;
    } else if (old.state === "open") {
      if (r.what) {
        await github(token, "POST", `${issues}/${known}/comments`, {
          body: `The same failure was reported again from Win.apk:\n\n${fenced(r.what)}`,
        });
      }
      return reply(200, { url: old.html_url, number: known, duplicate: true });
    }
  }
  const made = await github(token, "POST", issues, issueOf(r, known));
  if (key) await limits(env, { op: "remember", key, number: made.number });
  return reply(201, { url: made.html_url, number: made.number });
}

// ---- GitHub, as the App ------------------------------------------------------------

async function github(token, method, path, body) {
  const res = await fetch("https://api.github.com" + path, {
    method,
    headers: {
      authorization: `Bearer ${token}`,
      accept: "application/vnd.github+json",
      "x-github-api-version": "2022-11-28",
      "user-agent": "winapk-report",
    },
    body: body ? JSON.stringify(body) : undefined,
  });
  if (!res.ok) {
    const error = new Error(`GitHub ${method} ${path}: ${res.status} ${(await res.text()).slice(0, 300)}`);
    error.status = res.status;
    throw error;
  }
  return res.json();
}

// A token for the one repository and its issues only; each lasts an hour.
let cached = { token: "", until: 0 };
async function installationToken(env) {
  if (cached.until > Date.now()) return cached.token;
  const jwt = await appJwt(env.GITHUB_APP_ID, env.GITHUB_APP_KEY);
  const { id } = await github(jwt, "GET", `/repos/${env.GITHUB_REPO}/installation`);
  const t = await github(jwt, "POST", `/app/installations/${id}/access_tokens`, {
    repositories: [env.GITHUB_REPO.split("/")[1]],
    permissions: { issues: "write" },
  });
  cached = { token: t.token, until: Date.now() + 50 * 60_000 };
  return cached.token;
}

export async function appJwt(appId, pem) {
  const now = Math.floor(Date.now() / 1000);
  const part = (o) => base64url(new TextEncoder().encode(JSON.stringify(o)));
  const text = `${part({ alg: "RS256", typ: "JWT" })}.${part({ iat: now - 60, exp: now + 540, iss: String(appId).trim() })}`;
  const key = await crypto.subtle.importKey("pkcs8", pkcs8(pem), { name: "RSASSA-PKCS1-v1_5", hash: "SHA-256" }, false, ["sign"]);
  const sig = await crypto.subtle.sign("RSASSA-PKCS1-v1_5", key, new TextEncoder().encode(text));
  return `${text}.${base64url(new Uint8Array(sig))}`;
}

// The key as WebCrypto takes it. GitHub's file is PKCS#1 ("BEGIN RSA PRIVATE KEY"): PKCS#8 is that with a header.
function pkcs8(pem) {
  const der = Uint8Array.from(atob(pem.replace(/-----[^-]+-----|\\n|\s/g, "")), (c) => c.charCodeAt(0));
  if (!pem.includes("RSA PRIVATE KEY")) return der;
  const tlv = (tag, data) => {
    const n = data.length;
    const len = n < 128 ? [n] : n < 256 ? [0x81, n] : [0x82, n >> 8, n & 255];
    return Uint8Array.from([tag, ...len, ...data]);
  };
  const rsa = [0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00];
  return tlv(0x30, [0x02, 0x01, 0x00, ...rsa, ...tlv(0x04, der)]);
}

const base64url = (bytes) =>
  btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
const hex = (buffer) => [...new Uint8Array(buffer)].map((b) => b.toString(16).padStart(2, "0")).join("");
const sha256 = async (s) => hex(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s)));

async function keyedHash(secret, s) {
  const utf8 = (t) => new TextEncoder().encode(t);
  const key = await crypto.subtle.importKey("raw", utf8(secret), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  return hex(await crypto.subtle.sign("HMAC", key, utf8(s)));
}

// ---- The counts, and which issue a failure has: one object for all ----------------------

async function limits(env, body) {
  const stub = env.LIMITS.get(env.LIMITS.idFromName("all"));
  return (await stub.fetch("https://limits/", { method: "POST", body: JSON.stringify(body) })).json();
}

export class Limits {
  constructor(ctx) {
    this.sql = ctx.storage.sql;
    this.sql.exec("CREATE TABLE IF NOT EXISTS sent (day INTEGER, sender TEXT, n INTEGER, PRIMARY KEY (day, sender))");
    this.sql.exec("CREATE TABLE IF NOT EXISTS hours (hour INTEGER PRIMARY KEY, n INTEGER)");
    this.sql.exec("CREATE TABLE IF NOT EXISTS failures (key TEXT PRIMARY KEY, number INTEGER, day INTEGER)");
  }

  async fetch(request) {
    const { op, sender, key, number } = await request.json();
    const day = Math.floor(Date.now() / 86_400_000);
    if (op === "take") {
      const hour = Math.floor(Date.now() / 3_600_000);
      this.sql.exec("DELETE FROM sent WHERE day < ?", day);
      this.sql.exec("DELETE FROM hours WHERE hour < ?", hour);
      const all = this.sql.exec("SELECT COALESCE(SUM(n), 0) AS n FROM sent WHERE day = ?", day).toArray()[0].n;
      const own = this.sql.exec("SELECT n FROM sent WHERE day = ? AND sender = ?", day, sender).toArray()[0]?.n ?? 0;
      if (all >= PER_DAY || own >= PER_SENDER) return Response.json({ ok: false });
      const now = this.sql.exec("SELECT n FROM hours WHERE hour = ?", hour).toArray()[0]?.n ?? 0;
      // The seconds until the next hour, when a report is taken again.
      if (now >= PER_HOUR) return Response.json({ ok: false, retry: (hour + 1) * 3600 - Math.floor(Date.now() / 1000) });
      this.sql.exec("INSERT INTO sent VALUES (?, ?, 1) ON CONFLICT (day, sender) DO UPDATE SET n = n + 1", day, sender);
      this.sql.exec("INSERT INTO hours VALUES (?, 1) ON CONFLICT (hour) DO UPDATE SET n = n + 1", hour);
      return Response.json({ ok: true });
    }
    if (op === "find") {
      this.sql.exec("DELETE FROM failures WHERE day < ?", day - REMEMBER_DAYS);
      return Response.json({ number: this.sql.exec("SELECT number FROM failures WHERE key = ?", key).toArray()[0]?.number ?? 0 });
    }
    this.sql.exec("INSERT OR REPLACE INTO failures VALUES (?, ?, ?)", key, number, day);
    return Response.json({});
  }
}
