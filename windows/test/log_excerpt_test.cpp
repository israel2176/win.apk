// log_excerpt_test.cpp -- winapk-log-excerpt-test: the lines of a log that "Report a problem" puts in the GitHub
// form (launcher/log_excerpt.h). No window and no Windows call.
//
//   winapk-log-excerpt-test

#include <cstdio>
#include <string>

#include "../launcher/log_excerpt.h"

namespace {

int g_failures = 0;

void check(const char* what, bool ok, const std::string& detail = "") {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        ++g_failures;
        if (!detail.empty()) std::printf("----\n%s----\n", detail.c_str());
    }
}

using winapk::launcher::log_excerpt::anonymize;
using winapk::launcher::log_excerpt::escaped_size;
using winapk::launcher::log_excerpt::excerpt;

bool has(const std::string& s, const std::string& what) { return s.find(what) != std::string::npos; }

std::string noise(int n, const char* tag = "[I] Win.apk.AppCl: findLibrary(crashlytics) -> cached") {
    std::string s;
    for (int i = 0; i < n; ++i) s += "   1." + std::to_string(100 + i) + " " + tag + " " + std::to_string(i) + "\n";
    return s;
}

}  // namespace

int main() {
    std::printf("anonymize\n");
    check("profile folder", anonymize(R"(C:\Users\Moshe Cohen\AppData\Local\Win.apk\logs)", "") ==
                                R"(C:\Users\%USERNAME%\AppData\Local\Win.apk\logs)");
    check("another user's folder too",
          anonymize(R"(dump: C:\Users\netfree\AppData\Local\x.dmp)", "moshe") == R"(dump: C:\Users\%USERNAME%\AppData\Local\x.dmp)");
    check("forward slashes and lower case", anonymize("c:/users/moshe/x", "") == "c:/users/%USERNAME%/x");
    check("Public stays", anonymize(R"(C:\Users\Public\wt)", "") == R"(C:\Users\Public\wt)");
    check("bare user name", anonymize("signed in as moshe7 on PC", "Moshe7") == "signed in as %USERNAME% on PC");
    check("user name inside a word stays", anonymize("moshe7x", "moshe7") == "moshe7x");
    check("short user name is left", anonymize("ab cd", "ab") == "ab cd");
    check("e-mail", anonymize("account=someone.x@gmail.com ok", "") == "account=<email> ok");
    check("object hash is not an e-mail", anonymize("android.os.Binder@6d06d69c", "") == "android.os.Binder@6d06d69c");
    check("Israeli mobile", anonymize("phone 052-123-4567.", "") == "phone <phone>.");
    check("+972", anonymize("tel=+972 52 1234567", "") == "tel=<phone>");
    check("hex address is not a phone", anonymize("rip 0x7ffadd16325f, 0x0521234567", "") == "rip 0x7ffadd16325f, 0x0521234567");
    check("stack offset is not a phone", anonymize("stack[+1296]: libGLESv2.dll+0x64b000", "") ==
                                             "stack[+1296]: libGLESv2.dll+0x64b000");

    std::printf("anonymize: what signs someone in\n");
    auto same = [](const char* line) { return anonymize(line, "") == line; };
    check("bearer token", anonymize("hdr: Bearer abcDEF123-._~+/=", "") == "hdr: Bearer <token>");
    check("bearer, any case", anonymize("sent 'bearer abcdefgh12345678'", "") == "sent 'bearer <token>'");
    check("a bearer of something else stays", same("the bearer of bad news"));
    check("Google access token", anonymize("got ya29.a0AfH6SMBx-3_Yz.q1 for x", "") == "got <token> for x");
    check("Google master and refresh tokens",
          anonymize("aas_et/AKppINZabc_123-x= then 1//0gABCDEFGHIJKLMNOPQRSTUVWXYZabcd_-", "") ==
              "<token> then <token>");
    check("Google API key", anonymize("k AIzaSyA1234567890abcdefghijklmnopqrstuv.", "") == "k <token>.");
    check("JWT",
          anonymize("id eyJhbGciOiJSUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiIxMjM0NTY3ODkwIn0.SflKxwRJSMeKKF2QT4fwpM ok", "") ==
              "id <token> ok");
    check("a word that starts like a token stays",
          same("eyJar is no token, playa29.x neither, v1//x, eyjafjallajokull.is.a.volcano.in.iceland"));
    check("Authorization header", anonymize("> Authorization: Basic dXNlcjpwYXNz", "") == "> Authorization: <secret>");
    check("Authorization in JSON",
          anonymize(R"({"authorization":"GoogleLogin auth=abc","a":1})", "") == R"({"authorization":"<secret>)");
    check("Cookie and Set-Cookie", anonymize("Cookie: SID=abc; HSID=def", "") == "Cookie: <secret>" &&
                                       anonymize("< set-cookie: NID=5=xyz; path=/", "") == "< set-cookie: <secret>");
    check("CookieManager stays", same("[I] CookieManager: flush done, cookies stored"));
    check("URL query values",
          anonymize("GET https://a.example/cb?code=4/0AbC-d&state=xyz&flag&x= HTTP/1.1", "") ==
              "GET https://a.example/cb?code=<value>&state=<value>&flag&x= HTTP/1.1");
    check("URL fragment and app scheme",
          anonymize("open \"myapp://auth#access_token=abc123&expires_in=3600\" now", "") ==
              "open \"myapp://auth#access_token=<value>&expires_in=<value>\" now");
    check("an e-mail in a query goes with its value",
          anonymize("https://x.example/login?email=someone@gmail.com&hl=he", "") ==
              "https://x.example/login?email=<value>&hl=<value>");
    check("a cookie parameter keeps the rest of the URL",
          anonymize("https://x.example/a?cookie=abc&b=1 done", "") ==
              "https://x.example/a?cookie=<value>&b=<value> done");
    check("a URL with no query stays", same("jar:file:///C:/x/app.apk!/classes.dex and http://localhost:8080/path"));
    check("a long nameless parameter",
          anonymize("https://x.example/dl?0123456789abcdef0123 ", "") == "https://x.example/dl?<value> ");
    check("password", anonymize("login user=dan password=hunter2, ok", "") == "login user=dan password=<secret>, ok");
    check("password in JSON", anonymize(R"({"Passwd":"pw","n":1})", "") == R"({"Passwd":"<secret>","n":1})");
    check("no password stays", same("hasPassword=true passwordVisible: false"));
    check("key=, token=, secret=",
          anonymize("api_key=0123456789abcdef0123456789abcdef&x", "") == "api_key=<secret>&x" &&
              anonymize("refreshToken: 'AbCdEfGhIjKlMnOp1234'", "") == "refreshToken: '<secret>'" &&
              anonymize(R"("client_secret":"GOCSPX-abcdefgh1234567_x")", "") == R"("client_secret":"<secret>")");
    check("a long value with no digit", anonymize("token=abcdefghijklmnopqrstuvwxyzABCDEFGH", "") == "token=<secret>");
    check("a token already replaced stays", anonymize("token=ya29.a0AfH6SMBx-3_Yz", "") == "token=<token>");
    check("what is named a key and is none stays",
          same("key=KEYCODE_DPAD_CENTER keyCode=66 KeyStore: loaded session=/data/user/0/com.a/files/s1234567 "
               "key: 0x7ffadd16325f0000"));
    check("an exception's name stays", same("java.security.InvalidKeyException: Keystore operation failed"));
    check("a crash line stays",
          same("[win.apk] crash: access violation writing 0x6c10 at igd10iumd64.dll+0xe325f (rip 0x7ffadd16325f)"));
    check("a frame stays", same("\tat com.auth.TokenStore$1.run(TokenStore.java:120)"));

    std::printf("excerpt: a Java crash in a long log\n");
    {
        std::string log = noise(2000);
        log += "   3.725 [E] Win.apk.Boot: FATAL EXCEPTION: main\n"
               "   3.725 Process: clalit.android, PID: 22936\n"
               "   3.725 java.lang.RuntimeException: Unable to start activity\n";
        for (int i = 0; i < 30; ++i) log += "   3.725 \tat a.b.C.m" + std::to_string(i) + "(Unknown Source)\n";
        log += "   3.725 Caused by: java.lang.UnsatisfiedLinkError: 'void q.a.b()'\n";
        for (int i = 0; i < 30; ++i) log += "   3.725 \tat x.y.Z.n" + std::to_string(i) + "(Unknown Source)\n";
        log += "   3.725 \n   3.725 [win.apk] exitProcess(268435466)\n";
        log += noise(40, "[I] cds: making the framework archive");
        const std::string out = excerpt(log, "moshe");
        check("names the exception", has(out, "FATAL EXCEPTION: main") && has(out, "Unable to start activity"), out);
        check("keeps Caused by", has(out, "Caused by: java.lang.UnsatisfiedLinkError"), out);
        check("first frames of both", has(out, "C.m0(") && has(out, "Z.n0(") && has(out, "Z.n7("), out);
        check("exitProcess", has(out, "exitProcess(268435466)"), out);
        check("the log's last line", has(out, "archive 39"), out);
        check("not the noise before", !has(out, "cached 10\n"), out);
        check("fits the budget", escaped_size(out) <= 4500 + 64, std::to_string(escaped_size(out)));
        check("marks the gaps", has(out, "...\n"), out);
        check("in the log's order", out.find("FATAL") < out.find("Caused by") && out.find("Caused by") < out.find("exitProcess"), out);
    }

    std::printf("excerpt: a native crash\n");
    {
        std::string log = noise(500);
        log += "[win.apk] crash: access violation writing 0x6c10 at igd10iumd64.dll+0xe325f (rip 0x7ffadd16325f)\n";
        for (int i = 0; i < 12; ++i) log += "[win.apk]   stack[+" + std::to_string(1296 + i * 8) + "]: libGLESv2.dll+0x64b000\n";
        log += "[win.apk] crash dump: C:\\Users\\Moshe\\AppData\\Local\\Win.apk\\logs\\crash-x.dmp; attach it\n";
        log += "[E] launcher: winapk-runtime.exe ended with 0xC0000005 (an access violation)\n";
        const std::string out = excerpt(log, "Moshe");
        check("the crash line", has(out, "access violation writing 0x6c10 at igd10iumd64.dll+0xe325f"), out);
        check("its stack", has(out, "stack[+1296]"), out);
        check("the dump, anonymous", has(out, R"(C:\Users\%USERNAME%\AppData)") && !has(out, "Moshe"), out);
        check("the launcher's line", has(out, "ended with 0xC0000005"), out);
    }

    std::printf("excerpt: a token in a line that is cut\n");
    {
        const std::string secret = "ya29." + std::string(5000, 'a') + "ZZ";
        const std::string out = excerpt("[E] FATAL EXCEPTION: main\njava.lang.Error: " + std::string(100, 'x') +
                                            " https://a.example/t?access_token=" + secret +
                                            "\nAuthorization: Bearer " + secret + "\n",
                                        "");
        check("nothing of it is left", !has(out, "ya29") && !has(out, "aaaa") && has(out, "access_token=<value>"), out);
    }

    std::printf("excerpt: no failure line\n");
    {
        std::string log = noise(300);
        log += "   2.000 [E] Win.apk.Net: connect failed: ECONNREFUSED\n";
        log += noise(300);
        const std::string out = excerpt(log, "");
        check("the [E] line", has(out, "ECONNREFUSED"), out);
        check("the last line", has(out, "cached 299\n"), out);
    }

    std::printf("excerpt: a small budget and an empty log\n");
    {
        std::string log = "[E] Win.apk.Boot: FATAL EXCEPTION: main\njava.lang.Error: x\n";
        for (int i = 0; i < 200; ++i) log += "\tat a.b.C.m" + std::to_string(i) + "(Unknown Source)\n";
        const std::string out = excerpt(log, "", 600);
        check("within 600", escaped_size(out) <= 600 + 64, std::to_string(escaped_size(out)));
        check("the exception still in", has(out, "java.lang.Error: x"), out);
        check("empty log", excerpt("", "").empty() && excerpt("\r\n\n  \n", "").empty());
        check("CRLF", !has(excerpt("a\r\nb\r\n", ""), "\r"));
    }

    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures;
}
