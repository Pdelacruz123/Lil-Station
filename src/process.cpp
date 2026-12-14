#include "process.h"

#include <windows.h>

#include <algorithm>

int RunProcess(const std::wstring& exe, const std::vector<std::wstring>& args,
               const std::function<void(const std::string&)>& onLine, const std::function<bool()>& cancelled,
               const std::function<void()>& onTick) {
    std::wstring cmd = QuoteArg(exe);
    for (const auto& a : args) cmd += L' ' + QuoteArg(a);
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());  // CreateProcessW puede modificarla
    cmdBuf.push_back(L'\0');

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);  // el hijo solo hereda el extremo de escritura

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    // Ruta completa en lpApplicationName: Windows no busca el programa en otras carpetas.
    const BOOL ok = CreateProcessW(exe.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr,
                                   nullptr, &si, &pi);
    CloseHandle(wr);  // si no, el pipe nunca se cierra del todo
    if (!ok) {
        CloseHandle(rd);
        if (job) CloseHandle(job);
        return -1;
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);  // antes de que corra: sus hijos quedan adentro
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    std::string pending;
    char chunk[4096];
    bool exited = false, wasCancelled = false;
    for (;;) {
        DWORD avail = 0;
        while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            DWORD got = 0;
            if (!ReadFile(rd, chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || !got) break;
            pending.append(chunk, got);
            for (size_t nl; (nl = pending.find('\n')) != std::string::npos; pending.erase(0, nl + 1)) {
                std::string line = pending.substr(0, nl);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                onLine(line);
            }
        }
        if (exited) break;  // ya se leyó lo último que dejó
        exited = WaitForSingleObject(pi.hProcess, 200) == WAIT_OBJECT_0;
        if (!exited && cancelled()) {
            if (job)
                TerminateJobObject(job, 1);
            else
                TerminateProcess(pi.hProcess, 1);
            wasCancelled = true;
        }
        onTick();
    }
    if (!pending.empty()) onLine(pending);

    DWORD code = DWORD(-1);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    if (job) CloseHandle(job);  // KILL_ON_JOB_CLOSE: no queda ningún hijo vivo
    return wasCancelled ? -1 : int(code);
}

std::wstring QuoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring q = L"\"";
    for (size_t i = 0;; ++i) {
        size_t slashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++slashes;
            ++i;
        }
        if (i == arg.size()) {  // las barras antes de la comilla final se duplican
            q.append(slashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {  // barras duplicadas + una más para escapar la comilla
            q.append(slashes * 2 + 1, L'\\');
            q += L'"';
        } else {
            q.append(slashes, L'\\');
            q += arg[i];
        }
    }
    return q + L'"';
}

bool FileExists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

unsigned long long FileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return (static_cast<unsigned long long>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
}

std::wstring FromUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
    std::string u(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), u.data(), n, nullptr, nullptr);
    return u;
}

std::wstring ExeDir() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (n < path.size()) {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);  // ruta más larga que el buffer
    }
    return path.substr(0, path.find_last_of(L'\\'));
}
