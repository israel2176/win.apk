// command_line.h -- one argument of a Windows command line, as the process it started reads it.
//
// The system broker learns which app a process is from the command line Windows recorded for it
// (host/binder_win.cpp, WinProcesses.commandLine). Only the arguments the runtime itself parses say that:
// a program an app runs as a child is this same executable started again as
//   winapk-runtime --exec ... <program> <the app's own arguments>
// (host/exec_main.cpp), and what follows the program is whatever the app wrote. Whether a line is such a
// child's is its first argument, which wmain reads before anything else (host/runtime_main.cpp).
// No Windows call: winapk-binder-test checks it.

#pragma once

#include <string>

namespace winapk {

// The argument at `index` of `line` (0: the program), split as the C runtime and CommandLineToArgvW split
// it: the program's name ends at its closing quote, or unquoted at whitespace; after it whitespace
// separates, "..." groups, 2n backslashes before a quote are n backslashes and 2n+1 are n and a literal
// quote, and "" inside quotes is one quote. Empty when the line has no such argument.
inline std::wstring command_line_argument(const std::wstring& line, int index) {
    size_t i = 0;
    const size_t n = line.size();
    auto blank = [&](size_t at) { return line[at] == L' ' || line[at] == L'\t'; };
    std::wstring cur;
    if (i < n && line[i] == L'"') {
        for (++i; i < n && line[i] != L'"'; ++i) cur += line[i];
        if (i < n) ++i;
    } else {
        for (; i < n && !blank(i); ++i) cur += line[i];
    }
    for (int at = 0;; ++at) {
        if (at == index) return cur;
        while (i < n && blank(i)) ++i;
        if (i >= n) return {};
        cur.clear();
        bool quoted = false;
        for (; i < n && (quoted || !blank(i)); ++i) {
            if (line[i] == L'\\') {
                size_t slashes = 0;
                while (i < n && line[i] == L'\\') { ++slashes; ++i; }
                if (i < n && line[i] == L'"') {
                    cur.append(slashes / 2, L'\\');
                    if (slashes % 2) cur += L'"';
                    else quoted = !quoted;
                } else {
                    cur.append(slashes, L'\\');
                    --i;
                }
            } else if (line[i] == L'"') {
                if (quoted && i + 1 < n && line[i + 1] == L'"') { cur += L'"'; ++i; }
                else quoted = !quoted;
            } else {
                cur += line[i];
            }
        }
    }
}

// Whether `line` started a program an app runs as a child (winapk-runtime --exec): a process with no
// arguments of the runtime's own past that word.
inline bool exec_child_command_line(const std::wstring& line) { return command_line_argument(line, 1) == L"--exec"; }

}  // namespace winapk
