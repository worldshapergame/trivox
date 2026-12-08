#include "update/updater.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mbedtls/sha256.h>
#include "core/json.h"
#include "core/util.h"
#include "net/http.h"
#include "update/archive.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__ANDROID__)
#include <jni.h>
#endif

// set by CMake for this file only (CMakeLists.txt): the CI run's number, the GitHub repository, and whether this
// build may update itself at all (not the Play Store build)
#ifndef TRIVOX_BUILD
#define TRIVOX_BUILD 0
#endif
#ifndef TRIVOX_UPDATE_REPO
#define TRIVOX_UPDATE_REPO ""
#endif
#ifndef TRIVOX_SELF_UPDATE
#define TRIVOX_SELF_UPDATE 1
#endif

namespace update {

namespace {
constexpr double kFirstCheck = 3;           // seconds after the game starts
constexpr double kInterval = 6 * 3600.0;    // between checks while it runs
constexpr double kRetry = 1800.0;           // after a check that failed
constexpr uint64_t kMaxPackage = 512ull << 20;

// a release's tag or file name: it goes into a download address and a file name
bool safeName(const std::string& s) {
  if (s.empty() || s.size() > 128 || s == "." || s == "..") return false;
  for (char c : s)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
      return false;
  return true;
}

bool isSha256Hex(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

struct Sha256 {
  mbedtls_sha256_context c;
  Sha256() {
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
  }
  ~Sha256() { mbedtls_sha256_free(&c); }
  void add(const uint8_t* d, size_t n) { mbedtls_sha256_update(&c, d, n); }
  std::string hex() {
    uint8_t out[32];
    mbedtls_sha256_finish(&c, out);
    return toHex(out, 32);
  }
};

#if defined(__ANDROID__)
std::string sha256OfFile(const std::string& path) {
  SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "rb");
  if (!io) return "";
  Sha256 h;
  std::vector<uint8_t> buf(1 << 16);
  size_t n;
  while ((n = SDL_ReadIO(io, buf.data(), buf.size())) > 0) h.add(buf.data(), n);
  SDL_CloseIO(io);
  return h.hex();
}
#endif

#if defined(_WIN32)
std::wstring widen(const std::string& s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
  return w;
}
std::string narrow(const std::wstring& w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}
std::string lastError() {
  DWORD e = GetLastError();
  wchar_t* msg = nullptr;
  FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0,
                 (LPWSTR)&msg, 0, nullptr);
  std::string s = msg ? strTrim(narrow(msg)) : strFormat("error %lu", (unsigned long)e);
  if (msg) LocalFree(msg);
  return s;
}
#endif

#if !defined(__ANDROID__)
// the running executable (symbolic links followed)
std::string exePath() {
#if defined(_WIN32)
  std::wstring buf(32768, L'\0');
  DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
  if (n == 0 || n >= buf.size()) return "";
  buf.resize(n);
  return narrow(buf);
#else
  char b[4096];
  ssize_t n = readlink("/proc/self/exe", b, sizeof(b) - 1);
  if (n <= 0) return "";
  b[n] = 0;
  std::string s = b;
  if (strEndsWith(s, " (deleted)")) s.resize(s.size() - 10);  // (replaced on disk since it started)
  return s;
#endif
}

std::string folderOf(const std::string& p) {
  size_t i = p.find_last_of("/\\");
  return i == std::string::npos ? "." : p.substr(0, i);
}

bool canWrite(const std::string& dir) {
  std::string probe = pathJoin(dir, ".trivox-update-check");
  SDL_IOStream* io = SDL_IOFromFile(probe.c_str(), "wb");
  if (!io) return false;
  bool ok = SDL_WriteIO(io, "x", 1) == 1;
  ok = SDL_CloseIO(io) && ok;
  removeFile(probe);
  return ok;
}

bool writeWhole(const std::string& path, const std::vector<uint8_t>& d) {
  SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "wb");
  if (!io) return false;
  bool ok = d.empty() || SDL_WriteIO(io, d.data(), d.size()) == d.size();
  return SDL_CloseIO(io) && ok;
}

// Puts the package's files in place of this copy's: the executable, and the files that come with it (the read-me,
// the icon and the licences) when this copy is in the folder the package unpacked to. The running game is not
// disturbed: Linux keeps the old file for it until it ends, and Windows lets a running program be renamed.
bool applyPackage(const std::string& archive, const std::string& exe, std::string& err, std::vector<std::string>& notes) {
  std::vector<uint8_t> a;
  if (!readFile(archive, a)) { err = "can't read the download"; return false; }
  std::vector<ArchiveEntry> es;
#if defined(_WIN32)
  if (!readZip(a.data(), a.size(), es, err)) return false;
  const char* exeName = "trivox.exe";
#else
  if (!readTarGz(a.data(), a.size(), es, err)) return false;
  const char* exeName = "trivox";
#endif
  std::vector<uint8_t>().swap(a);
  stripTopFolder(es);
  const ArchiveEntry* bin = nullptr;
  for (auto& e : es)
    if (e.path == exeName) bin = &e;
  if (!bin) { err = std::string("the package has no ") + exeName; return false; }
  const std::vector<uint8_t>& b = bin->data;
#if defined(_WIN32)
  bool looksRight = b.size() > 2 && b[0] == 'M' && b[1] == 'Z';
#else
  bool looksRight = b.size() > 4 && ((b[0] == 0x7f && b[1] == 'E' && b[2] == 'L' && b[3] == 'F') || (b[0] == '#' && b[1] == '!'));
#endif
  if (!looksRight) { err = std::string("the package's ") + exeName + " is not a program"; return false; }

  std::string dir = folderOf(exe);
  if (fileExists(pathJoin(dir, "licenses"))) {
    for (auto& e : es) {
      if (&e == bin) continue;
      std::string target = pathJoin(dir, e.path);
      makeDirs(folderOf(target));
      if (!writeFile(target, e.data.data(), e.data.size())) { notes.push_back("could not update " + e.path); continue; }
#if !defined(_WIN32)
      if (e.executable) chmod(target.c_str(), 0755);
#endif
    }
  }

  std::string fresh = exe + ".new";
  if (!writeWhole(fresh, b)) {
    removeFile(fresh);
    err = "can't write " + fresh;
    return false;
  }
#if defined(_WIN32)
  // the running program can't be overwritten, but it can be moved aside (and is deleted at the next start)
  std::wstring w = widen(exe), wf = widen(fresh), old = widen(exe + ".old");
  DeleteFileW(old.c_str());
  if (!MoveFileExW(w.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    // (an .old still running from an earlier update this session: move this one elsewhere)
    old = widen(exe + strFormat(".old%u", (unsigned)GetTickCount()));
    if (!MoveFileExW(w.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
      err = "can't move " + exe + " aside: " + lastError();
      DeleteFileW(wf.c_str());
      return false;
    }
  }
  if (!MoveFileExW(wf.c_str(), w.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    err = "can't put the new version in place: " + lastError();
    MoveFileExW(old.c_str(), w.c_str(), MOVEFILE_REPLACE_EXISTING);
    DeleteFileW(wf.c_str());
    return false;
  }
#else
  struct stat st;
  chmod(fresh.c_str(), stat(exe.c_str(), &st) == 0 ? ((st.st_mode & 07777) | 0700) : 0755);
  if (rename(fresh.c_str(), exe.c_str()) != 0) {  // (atomic: the old file or the new one, never half)
    err = "can't put the new version in place: " + std::string(strerror(errno));
    removeFile(fresh);
    return false;
  }
#endif
  return true;
}
#endif  // !__ANDROID__

#if defined(__ANDROID__) && TRIVOX_SELF_UPDATE
// Hands the APK to Android's installer (Updater.java, in the test builds only). Empty when it was handed over.
std::string androidInstall(const std::string& apk, const std::string& resultPath) {
  JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
  if (!env || env->PushLocalFrame(32) != 0) return "Java is not available";
  std::string err;
  jobject activity = (jobject)SDL_GetAndroidActivity();
  if (!activity) {
    err = "the game's activity is not available";
  } else {
    // (this thread has no Java code on it, so the app's classes come from the activity's class loader)
    jclass actCls = env->GetObjectClass(activity);
    jmethodID getLoader = env->GetMethodID(actCls, "getClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = env->CallObjectMethod(activity, getLoader);
    jclass loaderCls = env->FindClass("java/lang/ClassLoader");
    jmethodID loadClass = env->GetMethodID(loaderCls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jclass upd = (jclass)env->CallObjectMethod(loader, loadClass, env->NewStringUTF("io.github.worldshapergame.trivox.Updater"));
    if (env->ExceptionCheck() || !upd) {
      env->ExceptionClear();
      err = "this build can't install updates";
    } else {
      jmethodID install = env->GetStaticMethodID(upd, "install", "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
      if (env->ExceptionCheck() || !install) {
        env->ExceptionClear();
        err = "this build can't install updates";
      } else {
        jstring res = (jstring)env->CallStaticObjectMethod(upd, install, activity, env->NewStringUTF(apk.c_str()),
                                                           env->NewStringUTF(resultPath.c_str()));
        if (env->ExceptionCheck()) {
          env->ExceptionClear();
          err = "the installer failed";
        } else if (res) {
          const char* c = env->GetStringUTFChars(res, nullptr);
          err = c ? c : "the installer failed";
          if (c) env->ReleaseStringUTFChars(res, c);
        }
      }
    }
  }
  env->PopLocalFrame(nullptr);
  return err;
}
#endif
}  // namespace

// ------------------------------------------------------------------ the release's description
const Manifest::File* Manifest::find(const std::string& name) const {
  for (auto& f : files)
    if (f.name == name) return &f;
  return nullptr;
}

std::string Manifest::label() const {
  if (tag.size() > 1 && tag[0] == 'v' && tag[1] >= '0' && tag[1] <= '9') return tag;
  return strFormat("build %d", build);
}

// update.json (tools/update_manifest.py). Games read the fields they know: new fields can be added freely, but a
// new "format" stops every older game from updating, so it is only for changes they must not misread.
bool parseManifest(const std::string& text, Manifest& m, std::string& err) {
  m = Manifest();
  bool ok = false;
  Json j = Json::parse(text, &ok);
  if (!ok || j.type != Json::Obj || j["format"].i(0) != 1) { err = "the release's update.json can't be read"; return false; }
  m.build = j["build"].i(0);
  m.tag = j["tag"].str();
  m.commit = j["commit"].str();
  if (m.build <= 0 || !safeName(m.tag)) { err = "the release's update.json names no build"; return false; }
  const Json& fs = j["files"];
  for (size_t i = 0; i < fs.size(); i++) {
    Manifest::File f;
    f.name = fs[i]["name"].str();
    f.sha256 = strLower(fs[i]["sha256"].str());
    double size = fs[i]["size"].num(-1);
    if (!safeName(f.name) || !isSha256Hex(f.sha256) || size <= 0 || size > 9e15) {
      err = "the release's update.json lists a file wrongly";
      return false;
    }
    f.size = (uint64_t)size;
    m.files.push_back(f);
  }
  return true;
}

// ------------------------------------------------------------------ this copy
int currentBuild() {
  const char* e = getenv("TRIVOX_UPDATE_BUILD");
  if (e && *e) return atoi(e);
  return TRIVOX_BUILD;
}

std::string apiUrl() {
  const char* e = getenv("TRIVOX_UPDATE_URL");
  std::string u = e && *e ? e : (std::string(TRIVOX_UPDATE_REPO).empty() ? "" : "https://api.github.com/repos/" TRIVOX_UPDATE_REPO);
  while (!u.empty() && u.back() == '/') u.pop_back();
  return u;
}

std::string releasesUrl() {
  const char* e = getenv("TRIVOX_UPDATE_URL");
  if (e && *e) return apiUrl();
  return std::string(TRIVOX_UPDATE_REPO).empty() ? "" : "https://github.com/" TRIVOX_UPDATE_REPO "/releases";
}

// ------------------------------------------------------------------ the token
bool tokenLooksRight(const std::string& t) {
  if (t.size() < 20 || t.size() > 255) return false;
  for (char c : t)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
  return true;
}

bool saveToken(const std::string& path, const std::string& token) {
  if (token.empty()) {
    removeFile(path);
    return !fileExists(path);
  }
  if (!tokenLooksRight(token)) return false;
  std::string tmp = path + ".new";
  bool ok;
#if defined(_WIN32)
  // sealed to this Windows user: the file is no use copied elsewhere, or read by another user
  DATA_BLOB in{(DWORD)token.size(), (BYTE*)token.data()}, out{0, nullptr};
  if (!CryptProtectData(&in, L"Trivox GitHub token", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
  SDL_IOStream* io = SDL_IOFromFile(tmp.c_str(), "wb");
  ok = io && SDL_WriteIO(io, out.pbData, out.cbData) == out.cbData;
  if (io) ok = SDL_CloseIO(io) && ok;
  LocalFree(out.pbData);
#else
  // only this user may read it (on Android the app's own storage already keeps it from other apps)
  removeFile(tmp);
  int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  ok = fchmod(fd, 0600) == 0 && write(fd, token.data(), token.size()) == (ssize_t)token.size();
  ok = close(fd) == 0 && ok;
#endif
  if (ok) ok = renameFile(tmp, path);
  if (!ok) removeFile(tmp);
  return ok;
}

std::string loadToken(const std::string& path) {
  std::vector<uint8_t> d;
  if (path.empty() || !readFile(path, d) || d.empty()) return "";
#if defined(_WIN32)
  DATA_BLOB in{(DWORD)d.size(), d.data()}, out{0, nullptr};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
  std::string t((const char*)out.pbData, out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
#else
  std::string t(d.begin(), d.end());
#endif
  t = strTrim(t);
  return tokenLooksRight(t) ? t : "";
}

const char* packageName() {
#if defined(__ANDROID__)
  return "trivox-android.apk";
#elif defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
  return "trivox-windows-x86_64.zip";
#elif defined(__linux__) && defined(__x86_64__)
  return "trivox-linux-x86_64.tar.gz";
#else
  return nullptr;
#endif
}

bool supported() { return TRIVOX_SELF_UPDATE && currentBuild() > 0 && !apiUrl().empty() && packageName(); }

// ------------------------------------------------------------------ the updater
Updater& Updater::get() {
  static Updater u;
  return u;
}

Updater::~Updater() { stop(); }

void Updater::say(const char* fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (cli_) {
    std::printf("%s\n", buf);
    std::fflush(stdout);
  } else {
    logInfo("[update] %s", buf);
  }
}

void Updater::setStatus(State s, const std::string& release, const std::string& detail) {
  {
    std::lock_guard<std::mutex> l(mu_);
    st_.state = s;
    st_.release = release;
    st_.detail = detail;
    st_.progress = 0;
  }
  if (!detail.empty()) say("%s", detail.c_str());
}

Status Updater::status() {
  std::lock_guard<std::mutex> l(mu_);
  Status s = st_;
  if (!supported() || (!enabled_ && s.state == State::Idle)) s.state = State::Off;
  return s;
}

void Updater::init(const std::string& dataDir, int argc, char** argv) {
  if (inited_) return;
  inited_ = true;
  for (int i = 0; i < argc; i++) args_.push_back(argv[i]);
  dir_ = pathJoin(dataDir, "update");
  tokenPath_ = pathJoin(dataDir, "github-token");  // (not in dir_: that is cleared after an update)
  if (!supported()) return;
  makeDirs(dir_);
  st_.state = State::Idle;
#if defined(__ANDROID__)
  // An APK downloaded earlier: installed by now (it is this copy, or older), or still waiting to be.
  std::string text;
  Json r = readTextFile(pathJoin(dir_, "ready.json"), text) ? Json::parse(text) : Json();
  std::string apk = r["file"].str();
  if (r["build"].i(0) > currentBuild() && !apk.empty() && fileExists(apk)) {
    haveBuild_ = r["build"].i(0);
    st_.state = State::Ready;
    st_.release = r["label"].str();
    st_.pageUrl = r["page"].str();
    // the installer's answer last time: when it did not install (cancelled, or failed), the player is not asked
    // again at every start; the title screen still offers it
    std::string res;
    if (readTextFile(apk + ".result", res)) {
      auto lines = strSplit(res, '\n');
      st_.detail = "The last install did not finish" + (lines.size() > 1 && !strTrim(lines[1]).empty() ? ": " + strTrim(lines[1]) : std::string("."));
    } else {
      autoInstall_ = true;
    }
  } else {
    removeTree(dir_);
    makeDirs(dir_);
  }
#else
  std::string exe = exePath();
  // what an update left behind: the old executable (Windows), a new one that never got in place, the download
  std::string folder = folderOf(exe), name = pathFilename(exe);
  for (auto& f : listDir(folder))
    if (f.compare(0, name.size() + 4, name + ".old") == 0 || f == name + ".new") removeFile(pathJoin(folder, f));
  if (packageName()) {
    removeFile(pathJoin(dir_, packageName()));
    removeFile(pathJoin(dir_, std::string(packageName()) + ".part"));
  }
  // A build that was put in place, yet this copy still says it is older: the package's game does not carry the
  // build number its release says. Installing it again would never end, so it is skipped.
  std::string text;
  if (readTextFile(pathJoin(dir_, "applied.json"), text)) {
    Json a = Json::parse(text);
    if (a["exe"].str() == exe && a["build"].i(0) > currentBuild()) {
      skipBuild_ = a["build"].i(0);
      logError("[update] build %d was installed, but this is build %d: not installing it again", skipBuild_, currentBuild());
    } else {
      removeFile(pathJoin(dir_, "applied.json"));
    }
  }
#endif
  haveBuild_ = std::max(haveBuild_, currentBuild());
}

void Updater::setEnabled(bool on) {
  if (!supported()) return;
  std::lock_guard<std::mutex> l(mu_);
  enabled_ = on;
  if (on && !th_.joinable() && !quit_) th_ = std::thread([this] { loop(); });
  cv_.notify_all();
}

void Updater::checkNow() {
  if (!supported()) return;
  std::lock_guard<std::mutex> l(mu_);
  checkAsked_ = true;
  // (shown at once, before the thread gets to it)
  if (st_.state != State::Installed && st_.state != State::Ready && st_.state != State::Installing && st_.state != State::Downloading) {
    st_.state = State::Checking;
    st_.detail.clear();
  }
  if (!th_.joinable() && !quit_) th_ = std::thread([this] { loop(); });
  cv_.notify_all();
}

std::string Updater::token() {
  const char* e = getenv("TRIVOX_GITHUB_TOKEN");
  if (e && *e) return strTrim(e);
  std::lock_guard<std::mutex> l(mu_);
  if (!tokenLoaded_) {
    token_ = loadToken(tokenPath_);
    tokenLoaded_ = true;
  }
  return token_;
}

bool Updater::setToken(const std::string& t) {
  if (tokenPath_.empty() || !saveToken(tokenPath_, t)) return false;
  {
    std::lock_guard<std::mutex> l(mu_);
    token_ = t;
    tokenLoaded_ = true;
  }
  if (!t.empty()) checkNow();
  return true;
}

bool Updater::hasToken() { return !token().empty(); }

std::string Updater::tokenHint() {
  std::string t = token();
  if (t.empty()) return "";
  size_t pre = t.rfind("github_pat_", 0) == 0 ? 11 : t.size() > 4 && t[3] == '_' ? 4 : 0;
  return t.substr(0, pre) + "\xE2\x80\xA6" + t.substr(t.size() - 4);
}

void Updater::act() {
  std::lock_guard<std::mutex> l(mu_);
#if defined(__ANDROID__)
  if (st_.state == State::Ready) {
    installAsked_ = true;
    if (!th_.joinable() && !quit_) th_ = std::thread([this] { loop(); });
    cv_.notify_all();
  }
#else
  if (st_.state == State::Installed) restartAsked_ = true;
  else if (st_.state == State::Manual && !st_.pageUrl.empty()) SDL_OpenURL(st_.pageUrl.c_str());
#endif
}

void Updater::stop() {
  {
    std::lock_guard<std::mutex> l(mu_);
    quit_ = true;
    cancel_ = true;
    cv_.notify_all();
  }
  if (th_.joinable()) th_.join();
}

void Updater::loop() {
  double next = nowSeconds() + kFirstCheck;
  std::unique_lock<std::mutex> l(mu_);
  while (!quit_) {
    if (installAsked_ || (autoInstall_ && enabled_)) {
      installAsked_ = autoInstall_ = false;
      l.unlock();
      installApk();
      l.lock();
      continue;
    }
#if defined(__ANDROID__)
    if (st_.state == State::Installing) {
      // the installer's answer (Updater.java writes it); when the update installs, Android ends this game first
      std::string apk = pathJoin(dir_, strFormat("trivox-%d.apk", haveBuild_)), res;
      if (readTextFile(apk + ".result", res)) {
        auto lines = strSplit(res, '\n');
        int code = atoi(res.c_str());
        std::string why = lines.size() > 1 ? strTrim(lines[1]) : "";
        st_.state = State::Ready;
        st_.detail = code == 3 ? "The install was cancelled. Tap Install to try again."
                               : "Android did not install it" + (why.empty() ? std::string(".") : ": " + why);
        logInfo("[update] %s", st_.detail.c_str());
      } else if (nowSeconds() - installSince_ > 300) {
        // (no answer: its confirmation may not have shown, as when the game was in the background)
        st_.state = State::Ready;
        st_.detail = "Android's installer did not answer. Tap Install to try again.";
      }
    }
#endif
    bool due = checkAsked_ || (enabled_ && nowSeconds() >= next);
    if (due) {
      checkAsked_ = false;
      l.unlock();
      bool good = cycle();
      l.lock();
      next = nowSeconds() + (good ? kInterval : kRetry);
      continue;
    }
    double wait = st_.state == State::Installing ? 1.0 : enabled_ ? std::clamp(next - nowSeconds(), 0.05, 60.0) : 60.0;
    cv_.wait_for(l, std::chrono::milliseconds((long long)(wait * 1000)));
  }
}

bool Updater::cycle() {
  State before;
  {
    std::lock_guard<std::mutex> l(mu_);
    before = st_.state;
    // (an update that waits for a restart or an install stays on show while checking for a newer one)
    if (before != State::Installed && before != State::Ready && before != State::Installing) {
      st_.state = State::Checking;
      st_.detail.clear();
    }
  }
  bool pending = before == State::Installed || before == State::Ready || before == State::Installing;
  auto fail = [&](const std::string& why) {
    if (pending) {
      say("%s", why.c_str());
    } else {
      setStatus(State::Failed, "", why);
    }
    return false;
  };
  auto settle = [&](const std::string& why) {
    if (!pending) setStatus(State::UpToDate, "", why);
    else if (!why.empty()) say("%s", why.c_str());
    return true;
  };

  // GitHub's API: the releases (newest first; drafts are not shown to a token that only reads), then the files
  std::string api = apiUrl(), tok = token(), text, err;
  auto request = [&](HttpGet& g, bool file) {
    g.cancel = &cancel_;
    g.accept = file ? "application/octet-stream" : "application/vnd.github+json";
    g.headers = {{"X-GitHub-Api-Version", "2022-11-28"}};
    if (!tok.empty()) g.headers.push_back({"Authorization", "Bearer " + tok});
  };
  // why a request failed, in words a player can act on
  auto refused = [&](const HttpGet& g, const std::string& what) -> std::string {
    if (g.status == 401) return "GitHub refused the token (has it expired, or was it copied wrongly?). Paste a new one in Settings > Other.";
    if ((g.status == 403 || g.status == 429) && g.replyHeader("x-ratelimit-remaining") == "0")
      return tok.empty() ? "GitHub limits checks without a token from one network: trying again later."
                         : "GitHub limits how often a token checks: trying again later.";
    if (g.status == 403) {
      std::string msg = Json::parse(g.errorBody)["message"].str();
      return "GitHub refused" + (msg.empty() ? std::string(".") : ": " + msg + ".") +
             (tok.empty() ? "" : " The token needs read access to the contents of the game's repository.");
    }
    return "Could not " + what + ": " + g.error;
  };
  HttpGet g;
  request(g, false);
  g.maxBytes = 8 << 20;
  if (!g.fetch(api + "/releases?per_page=30", text)) {
    if (cancel_) return true;
    // (GitHub answers 404 for a private repository to whoever may not see it)
    if (g.status == 404 && tok.empty())
      return fail("Can't see the game's releases: its repository is private, so updates need a GitHub token that may "
                  "read it (Settings > Other).");
    if (g.status == 404) return fail("The token can't see the game's releases: it needs read access to the contents of its repository.");
    return fail(refused(g, "check for updates"));
  }
  bool parsed = false;
  Json list = Json::parse(text, &parsed);
  if (!parsed || list.type != Json::Arr) return fail("GitHub's list of releases can't be read.");
  // the two releases a game follows: "latest" (every build on main) and the newest proper one (a v* tag)
  const Json *latest = nullptr, *proper = nullptr;
  for (size_t i = 0; i < list.size(); i++) {
    const Json& r = list[i];
    if (r["draft"].boolean(false)) continue;
    if (r["tag_name"].str() == "latest") {
      if (!latest) latest = &r;
    } else if (!r["prerelease"].boolean(false) && !proper) {
      proper = &r;
    }
  }
  // a file of a release: its address in the API (where the token may go), or empty
  HttpUrl apiAt;
  apiAt.parse(api);
  auto assetUrl = [&](const Json& r, const std::string& name) -> std::string {
    const Json& as = r["assets"];
    for (size_t i = 0; i < as.size(); i++) {
      if (as[i]["name"].str() != name) continue;
      std::string u = as[i]["url"].str();
      HttpUrl at;
      if (!at.parse(u) || at.tls != apiAt.tls || strLower(at.host) != strLower(apiAt.host) || at.port != apiAt.port) return "";
      return u;
    }
    return "";
  };
  Manifest m;
  const Json* rel = nullptr;
  for (const Json* r : {latest, proper}) {
    if (!r) continue;
    std::string u = assetUrl(*r, "update.json");
    if (u.empty()) continue;  // (still being built: CI puts update.json in last)
    HttpGet mg;
    request(mg, true);
    mg.maxBytes = 1 << 20;
    std::string mt;
    if (!mg.fetch(u, mt)) {
      if (cancel_) return true;
      return fail(refused(mg, "check for updates"));
    }
    Manifest rm;
    if (!parseManifest(mt, rm, err)) return fail(err);
    if (rm.build > m.build) {
      m = rm;
      rel = r;
    }
  }
  if (!rel) return settle("No release to update from yet.");
  std::string newest = m.label() == strFormat("build %d", m.build) ? m.label() : m.label() + strFormat(" (build %d)", m.build);
  say("the newest release is %s; this is build %d", newest.c_str(), currentBuild());
  if (m.build <= haveBuild_) return settle("");
  if (m.build == skipBuild_) return settle(strFormat("Build %d is not installed again (it did not start as itself).", m.build));
  const Manifest::File* f = m.find(packageName());
  if (!f) return settle(std::string("The newest release has no ") + packageName() + ".");
  if (f->size > kMaxPackage) return fail("The update is too big.");
  std::string fileUrl = assetUrl(*rel, f->name);
  if (fileUrl.empty()) return fail(m.label() + " has no " + f->name + " in its release yet.");
  std::string page = (*rel)["html_url"].str();
  {
    std::lock_guard<std::mutex> l(mu_);
    st_.pageUrl = page;
  }
#if !defined(__ANDROID__)
  std::string exe = exePath();
  if (exe.empty() || !canWrite(folderOf(exe))) {
    setStatus(State::Manual, m.label(), "Trivox " + m.label() + " is out, but this copy's folder can't be written, so it can't update itself.");
    return true;
  }
#endif

  // the download, checked against the release's size and SHA-256 as it comes
  setStatus(State::Downloading, m.label(), "");
  say("downloading %s (%.1f MB)", f->name.c_str(), f->size / 1048576.0);
  std::string dest = pathJoin(dir_, f->name), part = dest + ".part";
  SDL_IOStream* io = SDL_IOFromFile(part.c_str(), "wb");
  if (!io) return fail("Can't write the update into " + dir_ + ".");
  Sha256 hash;
  HttpGet d;
  request(d, true);
  d.timeoutMs = 30000;
  d.maxBytes = f->size;
  d.progress = [&](uint64_t got, uint64_t) {
    std::lock_guard<std::mutex> l(mu_);
    st_.progress = (float)((double)got / (double)f->size);
  };
  uint64_t got = 0;
  bool ok = d.fetchTo(fileUrl, [&](const uint8_t* p, size_t n) {
    hash.add(p, n);
    got += n;
    if (SDL_WriteIO(io, p, n) == n) return true;
    d.error = "can't write the download (is the storage full?)";
    return false;
  });
  ok = SDL_CloseIO(io) && ok;
  const char* mismatch = "The download did not match the release (damaged on the way?), so it was not used.";
  if (!ok) {
    removeFile(part);
    if (cancel_) return true;
    return fail(d.tooBig ? mismatch : refused(d, "download the update"));
  }
  if (got != f->size || hash.hex() != f->sha256) {
    removeFile(part);
    return fail(mismatch);
  }

#if defined(__ANDROID__)
  // kept until Android has installed it: removed at the first start of the new version
  std::string apk = pathJoin(dir_, strFormat("trivox-%d.apk", m.build));
  for (auto& old : listDir(dir_))
    if (old != pathFilename(part)) removeFile(pathJoin(dir_, old));
  if (!renameFile(part, apk)) {
    removeFile(part);
    return fail("Can't keep the update in " + dir_ + ".");
  }
  Json r = Json::object();
  r["build"] = m.build;
  r["label"] = m.label();
  r["file"] = apk;
  r["sha256"] = f->sha256;
  r["page"] = page;
  writeTextFile(pathJoin(dir_, "ready.json"), r.dump());
  haveBuild_ = m.build;
  setStatus(State::Ready, m.label(), "Trivox " + m.label() + " is downloaded and ready to install.");
  return true;
#else
  if (!renameFile(part, dest)) {
    removeFile(part);
    return fail("Can't keep the update in " + dir_ + ".");
  }
  std::vector<std::string> notes;
  ok = applyPackage(dest, exe, err, notes);
  removeFile(dest);
  for (auto& n : notes) say("%s", n.c_str());
  if (!ok) return fail("Could not install the update: " + err);
  Json a = Json::object();
  a["build"] = m.build;
  a["exe"] = exe;
  writeTextFile(pathJoin(dir_, "applied.json"), a.dump());
  haveBuild_ = m.build;
  setStatus(State::Installed, m.label(), "Trivox " + m.label() + " is installed: it starts next time.");
  return true;
#endif
}

void Updater::installApk() {
#if defined(__ANDROID__) && TRIVOX_SELF_UPDATE
  std::string apk = pathJoin(dir_, strFormat("trivox-%d.apk", haveBuild_)), release;
  {
    std::lock_guard<std::mutex> l(mu_);
    if (st_.state != State::Ready) return;
    release = st_.release;
  }
  // (checked again: the file has waited in storage since it was downloaded)
  std::string text;
  Json r = readTextFile(pathJoin(dir_, "ready.json"), text) ? Json::parse(text) : Json();
  if (!fileExists(apk) || sha256OfFile(apk) != r["sha256"].str()) {
    removeTree(dir_);
    makeDirs(dir_);
    haveBuild_ = currentBuild();
    setStatus(State::Failed, "", "The downloaded update was damaged, so it was removed. It downloads again at the next check.");
    return;
  }
  removeFile(apk + ".result");
  installSince_ = nowSeconds();
  setStatus(State::Installing, release, "Installing Trivox " + release + "...");
  std::string err = androidInstall(apk, apk + ".result");
  if (!err.empty()) setStatus(State::Ready, release, "Could not install the update: " + err);
#endif
}

void Updater::relaunch() {
#if !defined(__ANDROID__)
  if (!restartAsked_) return;
  std::string exe = exePath();
  if (exe.empty()) return;
#if defined(_WIN32)
  std::wstring w = widen(exe), cmd = GetCommandLineW();
  STARTUPINFOW si;
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi;
  if (CreateProcessW(w.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  } else {
    logError("[update] could not start %s: %s", exe.c_str(), lastError().c_str());
  }
#else
  // the new version takes this process's place; nothing this one had open goes with it
  if (DIR* d = opendir("/proc/self/fd")) {
    int self = dirfd(d);
    while (dirent* e = readdir(d)) {
      int fd = atoi(e->d_name);
      if (fd > 2 && fd != self) fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    closedir(d);
  }
  std::vector<std::string> args = args_;
  if (args.empty()) args.push_back(exe);
  args[0] = exe;
  std::vector<char*> av;
  for (auto& a : args) av.push_back(a.data());
  av.push_back(nullptr);
  execv(exe.c_str(), av.data());
  logError("[update] could not start %s: %s", exe.c_str(), strerror(errno));
#endif
#endif
}

int Updater::runOnce() {
  cli_ = true;
  if (!TRIVOX_SELF_UPDATE || !packageName()) {
    say("This copy of Trivox does not update itself.");
    return 1;
  }
  if (currentBuild() <= 0 || apiUrl().empty()) {
    say("This copy of Trivox was not built by the project's CI (it has no build number), so it does not update itself.");
    return 1;
  }
  say("Trivox %s, build %d: checking %s", TRIVOX_VERSION, currentBuild(), releasesUrl().c_str());
  bool ok = cycle();
  State s;
  {
    std::lock_guard<std::mutex> l(mu_);
    s = st_.state;
  }
  if (s == State::UpToDate) say("Up to date.");
  return ok && (s == State::UpToDate || s == State::Installed) ? 0 : 1;
}

}  // namespace update
