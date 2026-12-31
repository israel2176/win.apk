// log_excerpt.h -- the part of a run or install log that goes into a problem report.
//
// "Report a problem" opens a GitHub form through its URL, which holds a few thousand characters at most, and most
// people never drag the log file in. So the form gets the lines that say what failed, picked from the log:
//
//   1. The failure itself: the first "FATAL EXCEPTION" (the Java exception and its "Caused by"s), "[win.apk] crash:"
//      (a native crash and its stack), "Fatal signal" / "Abort message", or "INSTALL_FAILED"; from that line to the
//      first blank line, 80 lines at most. In a stack trace the first frames of each exception are kept first.
//   2. The lines that say how it ended: the crash dump's name, exitProcess, "[E] launcher:".
//   3. The log's last lines, the newest first.
//   4. With no failure line in the log: its last "[E]" lines and its last lines.
//
// Lines go in by that priority until the budget, counted as the URL-escaped size, is spent; they come out in the
// log's order, with "..." where lines were left out. Every line is made anonymous first: the Windows user's folder
// (C:\Users\<name>\) becomes %USERNAME%, and e-mail addresses and phone numbers are replaced. So is what signs
// someone in, since the report becomes a public issue: the values of a URL's query, an Authorization or Cookie
// header, a bearer token, Google's tokens and API keys, a JWT, a password and a long value named as a key, a token
// or a secret.
//
// No Windows call here, so test/log_excerpt_test.cpp builds it with any compiler.

#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <regex>
#include <string>
#include <vector>

namespace winapk::launcher::log_excerpt {

// The size of `s` in a URL query value: unreserved characters stay, everything else is %XX per UTF-8 byte.
inline size_t escaped_size(const std::string& s) {
    size_t n = 0;
    for (const unsigned char c : s) {
        n += (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') ? 1 : 3;
    }
    return n;
}

inline bool contains(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

inline bool equals_ignore_case(const std::string& a, size_t pos, const std::string& b) {
    if (pos + b.size() > a.size()) return false;
    for (size_t i = 0; i < b.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[pos + i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// ---- What signs someone in -------------------------------------------------------------------------------------
// Scanned by hand, not with std::regex: these run over whole log lines, which can be very long, and each is one pass.

// A character of a secret as programs write them: base64, base64url, hex, or URL-escaped.
inline bool token_char(unsigned char c) {
    return std::isalnum(c) || c == '+' || c == '/' || c == '=' || c == '_' || c == '-' || c == '%';
}

// The values of every URL's query and fragment ("?code=...&state=...", "#access_token=..."): an OAuth redirect, a
// signed download link and a deep link carry their secret there. The names stay, they say what the URL was for.
inline std::string redact_queries(const std::string& line) {
    auto ends_url = [](unsigned char c) { return c <= ' ' || c == '"' || c == '\'' || c == '<' || c == '>'; };
    std::string out;
    size_t last = 0;
    for (size_t at = line.find("://"); at != std::string::npos; at = line.find("://", at)) {
        if (at == 0 || !std::isalpha(static_cast<unsigned char>(line[at - 1]))) {
            at += 3;
            continue;
        }
        size_t end = at + 3;
        while (end < line.size() && !ends_url(static_cast<unsigned char>(line[end]))) ++end;
        const size_t query = line.find_first_of("?#", at + 3);
        if (query < end) {
            out.append(line, last, query + 1 - last);
            for (size_t p = query + 1; p < end;) {
                size_t e = p;
                while (e < end && line[e] != '&' && line[e] != '#') ++e;
                const size_t eq = line.find('=', p);
                if (eq < e) {
                    out.append(line, p, eq + 1 - p);
                    if (eq + 1 < e) out += "<value>";
                } else if (e - p >= 16) {
                    out += "<value>";  // a parameter with no name, long enough to be a token
                } else {
                    out.append(line, p, e - p);
                }
                if (e < end) out += line[e];
                p = e + 1;
            }
            last = end;
        }
        at = end;
    }
    out.append(line, last, std::string::npos);
    return out;
}

// An Authorization, Cookie or Set-Cookie header ("Cookie: a=b; c=d", "\"Authorization\":\"Basic ...\""): its value
// runs to the end of the line, whatever the scheme.
inline std::string redact_headers(std::string line) {
    auto skip = [&](size_t p) {
        while (p < line.size() && (line[p] == ' ' || line[p] == '"' || line[p] == '\'' || line[p] == '\\')) ++p;
        return p;
    };
    for (const std::string name : {"authorization", "cookie"}) {
        for (size_t pos = 0; pos + name.size() <= line.size(); ++pos) {
            if (!equals_ignore_case(line, pos, name) ||
                (pos > 0 && std::isalnum(static_cast<unsigned char>(line[pos - 1])))) {
                continue;
            }
            size_t p = skip(pos + name.size());
            if (p >= line.size() || (line[p] != ':' && line[p] != '=')) continue;
            p = skip(p + 1);
            if (p >= line.size() || line[p] == '<') continue;  // no value, or one already replaced
            line.erase(p);
            line += "<secret>";
            break;
        }
    }
    return line;
}

// The token that follows `prefix` where the prefix starts a word: a run of `part` characters, `least` at least
// (and with a "." in it when `dotted`). A prefix that is a `word` of the line, not of the token, is one in any case
// and stays.
template <typename Part>
inline std::string redact_after(const std::string& line, const std::string& prefix, bool word, size_t least,
                                bool dotted, Part part) {
    std::string out;
    size_t last = 0;
    for (size_t pos = 0; pos + prefix.size() <= line.size();) {
        const unsigned char before = pos > 0 ? static_cast<unsigned char>(line[pos - 1]) : ' ';
        if (!(word ? equals_ignore_case(line, pos, prefix) : line.compare(pos, prefix.size(), prefix) == 0) ||
            std::isalnum(before) || before == '_') {
            ++pos;
            continue;
        }
        size_t end = pos + prefix.size();
        bool dot = false;
        while (end < line.size() && part(static_cast<unsigned char>(line[end]))) dot |= line[end++] == '.';
        if (end - pos - prefix.size() < least) {
            ++pos;
            continue;
        }
        if (dotted && !dot) {
            pos = end;  // no start further in this run has a "." either: one pass, however long the run
            continue;
        }
        out.append(line, last, pos - last);
        if (word) out.append(line, pos, prefix.size());
        out += "<token>";
        pos = last = end;
    }
    out.append(line, last, std::string::npos);
    return out;
}

// Tokens known by how they start, wherever they stand.
inline std::string redact_tokens(std::string line) {
    auto url64 = [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; };
    auto dotted = [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c == '.'; };
    auto any = [](unsigned char c) { return token_char(c) || c == '.' || c == '~'; };
    line = redact_after(line, "Bearer ", true, 8, false, any);
    line = redact_after(line, "ya29.", false, 10, false, dotted);    // Google's OAuth access token
    line = redact_after(line, "aas_et/", false, 10, false, any);     // Google's master token
    line = redact_after(line, "1//", false, 30, false, url64);       // Google's OAuth refresh token
    line = redact_after(line, "AIza", false, 30, false, url64);      // a Google API key
    line = redact_after(line, "eyJ", false, 30, true, dotted);       // a JWT: base64 of {"alg":...}, ".", the claims
    return line;
}

// A value by its name ("password=...", "api_key: ...", "\"refresh_token\":\"...\""): a password whatever it is; under
// a name of a key, a token or a secret only what looks like one, 16 token characters with a digit among them or 32
// without, so that "key=KEYCODE_ENTER", a path and an address stay.
inline std::string redact_named(const std::string& line) {
    auto ident = [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; };
    auto skip = [&](size_t p) {
        while (p < line.size() && (line[p] == ' ' || line[p] == '"' || line[p] == '\'' || line[p] == '\\')) ++p;
        return p;
    };
    std::string out;
    size_t last = 0;
    for (size_t i = 0; i < line.size();) {
        if (!ident(static_cast<unsigned char>(line[i]))) {
            ++i;
            continue;
        }
        size_t e = i;
        while (e < line.size() && ident(static_cast<unsigned char>(line[e]))) ++e;
        std::string name = line.substr(i, e - i);
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
        i = e;
        const bool password = contains(name, "password") || contains(name, "passwd");
        if (!password && !contains(name, "token") && !contains(name, "secret") && !contains(name, "key") &&
            !contains(name, "auth") && !contains(name, "credential") && !contains(name, "signature") &&
            !contains(name, "session")) {
            continue;
        }
        size_t p = skip(e);
        if (p >= line.size() || (line[p] != '=' && line[p] != ':')) continue;
        p = skip(p + 1);
        size_t v = p;
        if (password) {
            auto ends = [](unsigned char c) {
                return c <= ' ' || c == '"' || c == '\'' || c == '\\' || c == '&' || c == ',' || c == ';' || c == '<' ||
                       c == '>';
            };
            while (v < line.size() && !ends(static_cast<unsigned char>(line[v]))) ++v;
            const std::string value = line.substr(p, v - p);
            if (value.empty() || value == "true" || value == "false" || value == "null") continue;
        } else {
            bool digit = false;
            while (v < line.size() && token_char(static_cast<unsigned char>(line[v]))) {
                digit |= std::isdigit(static_cast<unsigned char>(line[v])) != 0;
                ++v;
            }
            if (v - p < 16 || (!digit && v - p < 32) || line[p] == '/' || line.compare(p, 2, "0x") == 0) continue;
        }
        out.append(line, last, p - last);
        out += "<secret>";
        i = last = v;
    }
    out.append(line, last, std::string::npos);
    return out;
}

// One line with the user's details taken out. `user` is the Windows user name (USERNAME), which can also appear
// outside a path (a "Users\<name>" folder that was renamed, a log line that names the account).
inline std::string anonymize(std::string line, const std::string& user) {
    // Any profile folder: C:\Users\<name>\ and the forward-slash spelling; the shared folders keep their names.
    static const std::regex profile(R"(([A-Za-z]:[\\/]+Users[\\/]+)([^\\/:*?"<>|\r\n]+))", std::regex::icase);
    std::string out;
    auto begin = std::sregex_iterator(line.begin(), line.end(), profile);
    size_t last = 0;
    for (auto it = begin; it != std::sregex_iterator(); ++it) {
        const std::smatch& m = *it;
        const std::string name = m[2].str();
        out.append(line, last, static_cast<size_t>(m.position(0)) - last);
        out += m[1].str();
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
        out += (lower == "public" || lower == "default" || lower == "all users") ? name : std::string("%USERNAME%");
        last = static_cast<size_t>(m.position(0) + m.length(0));
    }
    out.append(line, last, std::string::npos);
    line = std::move(out);

    // The bare user name, where it stands as a word of its own.
    if (user.size() >= 3) {
        auto word = [](unsigned char c) { return std::isalnum(c) || c == '_' || c >= 0x80; };
        for (size_t pos = 0; pos + user.size() <= line.size();) {
            if (equals_ignore_case(line, pos, user) &&
                (pos == 0 || !word(static_cast<unsigned char>(line[pos - 1]))) &&
                (pos + user.size() == line.size() || !word(static_cast<unsigned char>(line[pos + user.size()])))) {
                line.replace(pos, user.size(), "%USERNAME%");
                pos += 10;
            } else {
                ++pos;
            }
        }
    }

    // Before the e-mail addresses: a query's value is replaced whole, the address in it too.
    line = redact_named(redact_tokens(redact_headers(redact_queries(line))));

    static const std::regex email(R"([A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,})");
    line = std::regex_replace(line, email, "<email>");
    // Phone numbers: Israeli mobiles (05X-XXX-XXXX, +972-5X...) and international numbers written with a "+".
    static const std::regex phone(
        R"((^|[^0-9A-Za-z+])((\+972[- ]?|0)5[0-9][- ]?[0-9]{3}[- ]?[0-9]{4}|\+[1-9][0-9]{0,2}[- ]?[0-9][0-9 -]{6,14}[0-9])(?![0-9]))");
    line = std::regex_replace(line, phone, "$1<phone>");
    return line;
}

struct Picked {
    size_t index;   // line number in the log
    int priority;   // lower goes in first
};

// The excerpt of `log` (the log file's text, UTF-8) whose URL-escaped size is at most `budget`. Empty when the log
// is empty.
inline std::string excerpt(const std::string& log, const std::string& user, size_t budget = 4500) {
    constexpr size_t kMaxLine = 300;     // a longer line is cut; a translator command line runs to 400 characters
    constexpr size_t kMaxBlock = 80;     // lines of the failure block
    constexpr size_t kFirstFrames = 8;   // frames of each exception that go in with the block's text
    constexpr size_t kTail = 25;         // last lines of the log
    constexpr size_t kErrors = 10;       // "[E]" lines when no failure line is found

    std::vector<std::string> lines;
    for (size_t start = 0; start < log.size();) {
        size_t end = log.find('\n', start);
        if (end == std::string::npos) end = log.size();
        std::string line = log.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        start = end + 1;
    }
    while (!lines.empty() && lines.back().find_first_not_of(" \t") == std::string::npos) lines.pop_back();
    if (lines.empty()) return {};

    // A line's text after the runtime's "   3.725 " time stamp, if it has one.
    auto text = [&](size_t i) -> std::string {
        const std::string& l = lines[i];
        size_t p = l.find_first_not_of(' ');
        if (p == std::string::npos) return {};
        size_t q = p;
        while (q < l.size() && (std::isdigit(static_cast<unsigned char>(l[q])) || l[q] == '.')) ++q;
        if (q > p && q < l.size() && l[q] == ' ' && contains(l.substr(p, q - p), ".")) return l.substr(q + 1);
        return l.substr(p);
    };
    auto blank = [&](size_t i) { return text(i).find_first_not_of(" \t") == std::string::npos; };
    auto frame = [&](size_t i) {
        const std::string t = text(i);
        const size_t p = t.find_first_not_of(" \t");
        return p != std::string::npos && (t.compare(p, 3, "at ") == 0 || t.compare(p, 4, "... ") == 0 ||
                                          contains(t, "  stack[") || contains(t, "  #"));
    };

    std::vector<Picked> picked;
    auto pick = [&](size_t i, int priority) { picked.push_back({i, priority}); };

    size_t anchor = lines.size();
    for (size_t i = 0; i < lines.size() && anchor == lines.size(); ++i) {
        const std::string& l = lines[i];
        if (contains(l, "FATAL EXCEPTION") || contains(l, "[win.apk] crash:") || contains(l, "Fatal signal") ||
            contains(l, "Abort message") || contains(l, "INSTALL_FAILED") || contains(l, "Exception in thread \"main\"")) {
            anchor = i;
        }
    }
    if (anchor < lines.size()) {
        size_t frames = 0;
        for (size_t i = anchor; i < lines.size() && i < anchor + kMaxBlock; ++i) {
            if (i > anchor && blank(i)) break;
            if (frame(i)) {
                // The first frames of each exception, then the rest after everything else of note.
                pick(i, frames++ < kFirstFrames ? 1 : 4);
            } else {
                frames = 0;  // "Caused by:" starts the next exception's frames
                pick(i, 0);
            }
        }
    } else {
        size_t errors = 0;
        for (size_t i = lines.size(); i-- > 0 && errors < kErrors;) {
            if (contains(text(i), "[E] ")) {
                pick(i, 2);
                ++errors;
            }
        }
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& l = lines[i];
        if ((i > anchor || anchor == lines.size()) &&
            (contains(l, "crash dump:") || contains(l, "exitProcess(") || contains(l, "[E] launcher:"))) {
            pick(i, 1);
        }
    }
    // The tail, newest first: priority 3 for the last line, rising by one every five lines up.
    for (size_t k = 0; k < kTail && k < lines.size(); ++k) pick(lines.size() - 1 - k, 3 + static_cast<int>(k / 5));

    std::stable_sort(picked.begin(), picked.end(), [](const Picked& a, const Picked& b) { return a.priority < b.priority; });

    std::vector<std::string> shown(lines.size());
    std::vector<bool> in(lines.size(), false);
    size_t used = 0;
    for (const Picked& p : picked) {
        if (in[p.index]) continue;
        std::string line = anonymize(lines[p.index], user);
        if (line.size() > kMaxLine) {
            size_t cut = kMaxLine;
            while (cut > 0 && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;  // not mid-character
            line = line.substr(0, cut) + "...";
        }
        const size_t cost = escaped_size(line) + 3 + 12;  // the newline, and room for a "..." line before it
        if (used + cost > budget) continue;               // a shorter line further down may still fit
        used += cost;
        in[p.index] = true;
        shown[p.index] = std::move(line);
    }

    std::string out;
    bool gap = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (!in[i]) {
            gap = true;
            continue;
        }
        if (gap && !out.empty()) out += "...\n";
        gap = false;
        out += shown[i];
        out += '\n';
    }
    if (gap && !out.empty()) out += "...\n";
    return out;
}

}  // namespace winapk::launcher::log_excerpt
