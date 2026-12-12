#include "net/localai.h"
#include <cstdlib>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__ANDROID__) || defined(__EMSCRIPTEN__) || (defined(__APPLE__) && TARGET_OS_IPHONE)

bool localAiStart(int, std::string& why) {
  why = "a phone cannot run Ollama: run it on a PC on the same network and type .server http://THAT-PC:11434";
  return false;
}
void localAiStop() {}

#elif defined(_WIN32)

#include <windows.h>

static HANDLE g_job = nullptr;   // (the game's Ollama and the runners it starts: all end when the game ends)
static HANDLE g_proc = nullptr;

static bool fileThere(const std::wstring& p) {
  DWORD a = GetFileAttributesW(p.c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static std::wstring envW(const wchar_t* name) {
  wchar_t buf[1024];
  DWORD n = GetEnvironmentVariableW(name, buf, 1024);
  return n > 0 && n < 1024 ? std::wstring(buf, n) : std::wstring();
}
// where Ollama's installer puts it (for this user, or for everyone), else on the PATH
static std::wstring findOllama() {
  std::vector<std::wstring> at;
  std::wstring la = envW(L"LOCALAPPDATA"), pf = envW(L"ProgramFiles");
  if (!la.empty()) at.push_back(la + L"\\Programs\\Ollama\\ollama.exe");
  if (!pf.empty()) at.push_back(pf + L"\\Ollama\\ollama.exe");
  for (auto& p : at)
    if (fileThere(p)) return p;
  wchar_t found[1024];
  DWORD n = SearchPathW(nullptr, L"ollama.exe", nullptr, 1024, found, nullptr);
  return n > 0 && n < 1024 ? std::wstring(found, n) : std::wstring();
}
// (the player's own choice wins)
static void envDefault(const wchar_t* name, const std::wstring& v) {
  if (envW(name).empty()) SetEnvironmentVariableW(name, v.c_str());
}

bool localAiStart(int port, std::string& why) {
  if (g_proc && WaitForSingleObject(g_proc, 0) == WAIT_TIMEOUT) return true;  // (still starting, or answering now)
  if (g_proc) CloseHandle(g_proc), g_proc = nullptr;
  std::wstring exe = findOllama();
  if (exe.empty()) return why = "Ollama is not installed on this computer (ollama.com)", false;
  // faster answers and half the memory for what it reads (as Ollama's docs suggest for a graphics card)
  envDefault(L"OLLAMA_FLASH_ATTENTION", L"1");
  envDefault(L"OLLAMA_KV_CACHE_TYPE", L"q8_0");
  if (port != 11434) envDefault(L"OLLAMA_HOST", L"127.0.0.1:" + std::to_wstring(port));
  if (!g_job) {
    g_job = CreateJobObjectW(nullptr, nullptr);
    if (g_job) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
      li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
  }
  std::wstring cmd = L"\"" + exe + L"\" serve";
  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                      nullptr, &si, &pi))
    return why = "Ollama would not start (Windows error " + std::to_string(GetLastError()) + ")", false;
  if (g_job) AssignProcessToJobObject(g_job, pi.hProcess);
  ResumeThread(pi.hThread);
  CloseHandle(pi.hThread);
  g_proc = pi.hProcess;
  return true;
}

void localAiStop() {
  if (g_job) TerminateJobObject(g_job, 0), CloseHandle(g_job), g_job = nullptr;
  if (g_proc) CloseHandle(g_proc), g_proc = nullptr;
}

#else  // Linux, macOS

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
static pid_t g_pid = 0;

static bool runnable(const std::string& p) {
  struct stat st {};
  return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(p.c_str(), X_OK) == 0;
}
static std::string findOllama() {
  const char* path = std::getenv("PATH");
  std::string ps = path ? path : "";
  for (size_t a = 0; a <= ps.size();) {
    size_t b = ps.find(':', a);
    if (b == std::string::npos) b = ps.size();
    if (b > a && runnable(ps.substr(a, b - a) + "/ollama")) return ps.substr(a, b - a) + "/ollama";
    a = b + 1;
  }
  for (const char* p : {"/usr/local/bin/ollama", "/usr/bin/ollama", "/opt/homebrew/bin/ollama",
                        "/Applications/Ollama.app/Contents/Resources/ollama"})
    if (runnable(p)) return p;
  return {};
}

bool localAiStart(int port, std::string& why) {
  if (g_pid > 0) {
    int st = 0;
    if (waitpid(g_pid, &st, WNOHANG) == 0) return true;
    g_pid = 0;
  }
  std::string exe = findOllama();
  if (exe.empty()) return why = "Ollama is not installed on this computer (ollama.com)", false;
  setenv("OLLAMA_FLASH_ATTENTION", "1", 0);
  setenv("OLLAMA_KV_CACHE_TYPE", "q8_0", 0);
  if (port != 11434) setenv("OLLAMA_HOST", ("127.0.0.1:" + std::to_string(port)).c_str(), 0);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  for (int fd = 0; fd < 3; fd++) posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);
  posix_spawnattr_t at;
  posix_spawnattr_init(&at);
  posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);  // (its own group: ending it ends its runners too)
  posix_spawnattr_setpgroup(&at, 0);
  char* argv[] = {const_cast<char*>(exe.c_str()), const_cast<char*>("serve"), nullptr};
  pid_t pid = 0;
  int rc = posix_spawn(&pid, exe.c_str(), &fa, &at, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&at);
  if (rc != 0) return why = "Ollama would not start (error " + std::to_string(rc) + ")", false;
  g_pid = pid;
  return true;
}

void localAiStop() {
  if (g_pid <= 0) return;
  kill(-g_pid, SIGTERM);
  int st = 0;
  for (int i = 0; i < 30 && waitpid(g_pid, &st, WNOHANG) == 0; i++) usleep(100000);
  if (waitpid(g_pid, &st, WNOHANG) == 0) kill(-g_pid, SIGKILL), waitpid(g_pid, &st, 0);
  g_pid = 0;
}

#endif
