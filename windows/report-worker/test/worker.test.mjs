// node --test windows/report-worker/test/*.mjs : the worker with GitHub played by a stand-in; no network, no packages.
import assert from "node:assert";
import { createVerify, generateKeyPairSync } from "node:crypto";
import { DatabaseSync } from "node:sqlite";
import { test } from "node:test";
import worker, { Limits, failure, fenced, issueOf, parseReport, plainTitle, senderOf } from "../src/index.js";

const keys = generateKeyPairSync("rsa", { modulusLength: 2048 });
const pem = keys.privateKey.export({ type: "pkcs1", format: "pem" }); // as GitHub's download is

function setup() {
  const db = new DatabaseSync(":memory:");
  const sql = {
    exec(q, ...args) {
      const s = db.prepare(q);
      const rows = /^SELECT/.test(q) ? s.all(...args) : (s.run(...args), []);
      return { toArray: () => rows };
    },
  };
  const limits = new Limits({ storage: { sql } });
  const env = {
    GITHUB_APP_ID: "7",
    GITHUB_APP_KEY: pem,
    GITHUB_REPO: "o/r",
    LIMITS: { idFromName: (n) => n, get: () => ({ fetch: (u, i) => limits.fetch(new Request(u, i)) }) },
  };
  const gh = { issues: [], comments: [], fail: false };
  globalThis.fetch = async (url, init) => {
    const path = new URL(url).pathname;
    const auth = init.headers.authorization.slice(7);
    if (path === "/repos/o/r/installation" || path.startsWith("/app/")) {
      const [h, p, s] = auth.split(".");
      assert(createVerify("RSA-SHA256").update(`${h}.${p}`).verify(keys.publicKey, Buffer.from(s, "base64url")));
      return Response.json(path.startsWith("/app/") ? { token: "tok" } : { id: 3 });
    }
    assert.equal(auth, "tok");
    if (gh.fail) return new Response("no", { status: 500 });
    const body = init.body && JSON.parse(init.body);
    if (path.endsWith("/comments")) return gh.comments.push(body), Response.json({});
    if (init.method === "GET") {
      const issue = gh.issues[Number(path.split("/").pop()) - 1];
      return issue.gone ? new Response("gone", { status: issue.gone }) : Response.json(issue);
    }
    const n = gh.issues.push({ ...body, state: "open", number: gh.issues.length + 1 });
    gh.issues[n - 1].repository_url = "https://api.github.com/repos/o/r";
    gh.issues[n - 1].html_url = `https://github.com/o/r/issues/${n}`;
    return Response.json(gh.issues[n - 1], { status: 201 });
  };
  const send = (body, ip = "1.2.3.4", headers = {}) =>
    worker.fetch(new Request("https://w/report", {
      method: "POST",
      headers: { "content-type": "application/json", "cf-connecting-ip": ip, ...headers },
      body: typeof body === "string" ? body : JSON.stringify(body),
    }), env);
  return { env, gh, send };
}

const crash = "[I] start\n[E] FATAL EXCEPTION: main\nProcess: com.a, PID: 12\njava.lang.RuntimeException: bad 0x12ab\n\tat x";
const report = { app: "App", package: "com.a", appVersion: "1.2", winapk: "1.1.0", windows: "Windows 11", what: "", log: crash };

test("a report opens an issue", async () => {
  const { gh, send } = setup();
  const res = await send({ ...report, what: "נסגר" });
  assert.equal(res.status, 201);
  assert.deepEqual(await res.json(), { url: "https://github.com/o/r/issues/1", number: 1 });
  assert.equal(gh.issues[0].title, "App 1.2: נסגר");
  assert.deepEqual(gh.issues[0].labels, ["app"]);
  assert(!JSON.stringify(gh.issues).includes("1.2.3.4"));
});

test("the same failure is one issue while it is open", async () => {
  const { gh, send } = setup();
  await send(report);
  const again = await send({ ...report, what: "@someone it closed", log: crash.replace("12ab", "99ff").replace("12\n", "40\n") });
  assert.equal(again.status, 200);
  assert.equal((await again.json()).duplicate, true);
  assert.equal(gh.issues.length, 1);
  assert.match(gh.comments[0].body, /```text\n@someone it closed\n```/);
  gh.issues[0].state = "closed";
  assert.equal((await send(report)).status, 201);
  assert.match(gh.issues[1].body, /same failure as #1, which is closed/);
  assert.equal((await send({ ...report, winapk: "1.2.0" })).status, 201);
});

test("a failure whose issue is gone gets a new one", async () => {
  const { gh, send } = setup();
  assert.equal((await send(report)).status, 201);
  for (const gone of [410, 404]) {
    gh.issues.at(-1).gone = gone;
    const res = await send(report, `7.7.7.${gone}`);
    assert.equal(res.status, 201);
    assert.equal((await res.json()).number, gh.issues.length);
    assert(!gh.issues.at(-1).body.includes("same failure as"));
    // The new one is the failure's issue from then on.
    const again = await send(report, `7.7.8.${gone}`);
    assert.deepEqual([again.status, (await again.json()).number], [200, gh.issues.length]);
  }
  // Moved to another repository, where the redirect is answered.
  gh.issues.at(-1).repository_url = "https://api.github.com/repos/o/other";
  assert.equal((await send(report, "7.7.9.1")).status, 201);
  assert.equal(gh.issues.length, 4);
  // Any other answer is still GitHub not taking the report, and forgets nothing.
  gh.issues.at(-1).gone = 500;
  assert.equal((await send(report, "7.7.9.2")).status, 502);
  delete gh.issues.at(-1).gone;
  assert.equal((await send(report, "7.7.9.3")).status, 200);
  assert.equal(gh.issues.length, 4);
});

test("a sender's, the hour's and the day's limits", async (t) => {
  const { gh, send } = setup();
  const x = { ...report, log: "", what: "x" };
  let now = 20_000 * 86_400_000; // a day's first moment
  t.mock.method(Date, "now", () => now);
  for (let i = 0; i < 5; ++i) assert.equal((await send(x)).status, 201);
  assert.equal((await send(x)).status, 429);
  // One sender is an IPv6 /64, however its address is written, and an IPv4 address.
  for (let i = 0; i < 5; ++i) assert.equal((await send(x, `2001:db8:0:1:${i}::${i}`)).status, 201);
  assert.equal((await send(x, "2001:0DB8::1:aaaa:bbbb:cccc:dddd")).status, 429);
  assert.equal((await send(x, "2001:db8:0:2::1")).status, 201);
  assert.equal((await send(x, "::ffff:1.2.3.4")).status, 429);
  // An hour takes twenty from everyone, and says when the next one starts.
  now += 60_000;
  for (let i = 0; i < 9; ++i) assert.equal((await send(x, `5.5.5.${i}`)).status, 201);
  const burst = await send(x, "9.9.9.9");
  assert.equal(burst.status, 429);
  assert.equal(burst.headers.get("retry-after"), "3540");
  assert.equal(gh.issues.length, 20);
  for (let h = 1; h < 5; ++h) {
    now += 3_600_000;
    for (let i = 0; i < 20; ++i) assert.equal((await send(x, `6.${h}.5.${i}`)).status, 201);
    assert.equal((await send(x, "9.9.9.9")).status, 429);
  }
  now += 3_600_000;
  const spent = await send(x, "9.9.9.9");
  assert.equal(spent.status, 429);
  assert.equal(spent.headers.get("retry-after"), null);
  assert.equal(gh.issues.length, 100);
  now += 19 * 3_600_000; // the next day
  assert.equal((await send(x, "9.9.9.9")).status, 201);
});

test("who a sender is", () => {
  assert.equal(senderOf("1.2.3.4"), "1.2.3.4");
  assert.equal(senderOf("::ffff:1.2.3.4"), "1.2.3.4");
  assert.equal(senderOf("2001:db8:1:2:3:4:5:6"), "2001:db8:1:2::/64");
  assert.equal(senderOf("2001:0db8:0001:0002::6"), "2001:db8:1:2::/64");
  assert.equal(senderOf("2001:DB8::6"), "2001:db8:0:0::/64");
  assert.equal(senderOf("::1"), "0:0:0:0::/64");
  assert.equal(senderOf("fe80::1%eth0"), "fe80:0:0:0::/64");
  assert.notEqual(senderOf("2001:db8:1:2::1"), senderOf("2001:db8:1:3::1"));
  assert.equal(senderOf(""), "");
});

test("what is no report is refused, and opens nothing", async () => {
  const { env, gh, send } = setup();
  for (const bad of ["", "[]", "null", "{}", { ...report, app: "" }, { ...report, log: "" }, { ...report, app: 5 }])
    assert.equal((await send(bad)).status, 400);
  assert.equal((await send({ ...report, log: "x".repeat(100_001) })).status, 413);
  // The limit is in bytes, and a body that does not say its length is read no further than the limit.
  assert.equal((await send({ ...report, log: "", what: "x" }, "1.1.1.2", { "content-length": "100001" })).status, 413);
  assert.equal((await send(JSON.stringify({ ...report, what: "א".repeat(50_000) }))).status, 413);
  let pieces = 0;
  const endless = new ReadableStream({
    pull(c) {
      ++pieces;
      c.enqueue(new Uint8Array(10_000).fill(32));
    },
  }, { highWaterMark: 0 });
  const streamed = await worker.fetch(new Request("https://w/report", {
    method: "POST", headers: { "content-type": "application/json" }, body: endless, duplex: "half",
  }), env);
  assert.equal(streamed.status, 413);
  assert(pieces <= 12, `${pieces} pieces read`);
  const whole = new Blob([JSON.stringify({ ...report, what: "נסגר" })]).stream();
  const inPieces = await worker.fetch(new Request("https://w/report", {
    method: "POST", headers: { "content-type": "application/json", "cf-connecting-ip": "1.1.1.3" }, body: whole, duplex: "half",
  }), env);
  assert.equal(inPieces.status, 201);
  assert.equal(gh.issues.pop().title, "App 1.2: נסגר");
  assert.equal((await send(report, "1.1.1.1", { "content-type": "text/plain" })).status, 415);
  assert.equal((await worker.fetch(new Request("https://w/report"), env)).status, 405);
  assert.equal((await worker.fetch(new Request("https://w/"), env)).status, 404);
  assert.equal((await worker.fetch(new Request("https://w/report", { method: "POST", headers: { "content-type": "application/json" }, body: "{}" }), { ...env, GITHUB_APP_KEY: "" })).status, 503);
  gh.fail = true;
  assert.equal((await send(report)).status, 502);
  assert.equal(gh.issues.length, 0);
});

test("the sender's text stays text", () => {
  const evil = "```\n@all ![x](https://e/x.png)\n````\n#1";
  const f = fenced(evil);
  assert(f.startsWith("`````text\n") && f.endsWith("\n`````"));
  const r = parseReport(JSON.stringify({ ...report, app: "A\nB\u202e", what: evil }));
  assert.equal(r.app, "AB");
  const { title, body } = issueOf(r);
  assert(!title.includes("\n"));
  // The title has no code block: what would be a mention, a reference, a link, a picture or code is only text.
  const t = issueOf(parseReport(JSON.stringify({
    ...report, app: "@org/team", appVersion: "<b>#12", what: "![x](https://e/x.png) `c` [a](http://www.e.com) @all GH#7",
  }))).title;
  assert.equal(t, "＠org/team ‹b›＃12: !(x)(https: //e/x.png) 'c' (a)(http: //www e.com) ＠all GH＃7");
  assert(!/[@`\[\]<>]|#\d|:\/\/|www\./.test(t));
  assert.equal(plainTitle("App 1.2: java.lang.RuntimeException: bad # in a_b.C$1"), "App 1.2: java.lang.RuntimeException: bad # in a_b.C$1");
  // Nothing of it outside a code block.
  assert(!body.replace(/(`{3,})text\n[\s\S]*?\n\1(?=\n)/g, "").includes("@all"));
  const long = parseReport(JSON.stringify({ ...report, log: "x".repeat(60_000), what: "y".repeat(9000) }));
  assert(issueOf(long).body.length < 65_536);
});

test("the line that failed, without what differs between runs", () => {
  assert.equal(failure(crash), "java.lang.RuntimeException: bad #");
  assert.equal(failure("a\n[win.apk] crash: access violation reading 0x0 at x.exe+0x599b40 (rip 0x7ff7a0d89b40, thread 7820)"),
    "[win.apk] crash: access violation reading # at x.exe+# (rip #, thread #)");
  assert.equal(failure("nothing"), "");
});
