# The report server

**Report a problem > Send report** in Win.apk posts here, and this Cloudflare Worker opens the GitHub issue as a
GitHub App. The person reporting needs no GitHub account, and Win.apk holds no key.

`src/index.js` says what it takes and answers. The limits: five reports a day from one sender (an IPv4 address, or
an IPv6 address's /64), a hundred a day and twenty an hour from everyone, a request of 100,000 bytes; the same failure
of the same app and Win.apk version is one issue while that issue is open, and a new one once that issue is deleted or
moved. The sender's address is kept for the day as a keyed hash, and is never in the issue. Without its secrets the server answers 503, and
Win.apk offers GitHub's form instead.

## Test

```bash
node --test windows/report-worker/test/worker.test.mjs
```

GitHub is played by a stand-in: no network and no packages (Node 22 or newer). CI's launcher check runs it.

## Set up

1. **The GitHub App** that opens the issues. This link fills the form in:
   <https://github.com/settings/apps/new?name=winapk-reports&url=https://github.com/israel2176/win.apk&public=false&webhook_active=false&issues=write>.
   Press **Create GitHub App**, note the **App ID**, press **Generate a private key** (a `.pem` file is downloaded),
   then **Install App** on the `win.apk` repository only.
2. **The Worker**, from this folder: `npx wrangler deploy`. It answers at the address in `wrangler.jsonc`, which is
   the launcher's `kReportUrl`; a change to one is a change to both.
3. **Its secrets**: `npx wrangler secret put GITHUB_APP_ID`, and `npx wrangler secret put GITHUB_APP_KEY < the.pem`
   (the file as GitHub gave it). Or in Cloudflare's dashboard: the Worker > Settings > Variables and Secrets, type
   Secret. Then delete the `.pem`.

To stop taking reports, delete the secrets. To see failures: the Worker's logs (`npx wrangler tail`).
