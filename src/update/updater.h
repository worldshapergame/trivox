#pragma once
// Automatic updates from GitHub releases, for the copies downloaded from there. (The Play Store build has none:
// Google Play updates it, and its rules forbid any other way.)
//
// Every CI build carries a build number: the run number of the Build workflow, which also is the APK's versionCode.
// Every release carries update.json (tools/update_manifest.py): the build it was made from, and the size and
// SHA-256 of each of its files. A game looks at two releases when it starts and every few hours: "latest" (the
// pre-release CI refreshes with every push to main) and the newest proper release (a v* tag). When the newer of
// their builds is newer than its own, it downloads its platform's file, checks it, and then:
//  - Windows and Linux: puts the new version in place of this one on disk at once. The running game carries on;
//    the next start runs the new version, and the title screen's Restart button starts it now.
//  - Android: hands the APK to Android's installer, which asks the player to confirm. That happens when the game
//    starts (nothing is lost then), or at once with the title screen's Install button.
// Releases are read through GitHub's API (api.github.com/repos/<TRIVOX_UPDATE_REPO>/releases), which serves a
// private repository's too, to whoever has a token that may read it. The token (a read-only one the player makes
// and pastes in Settings) is kept apart from the settings: sealed to the Windows user with DPAPI on Windows, and
// elsewhere in a file only this user (on Android: this app) may read. It is sent to the API's host only, never to
// the host GitHub sends downloads on to.
//
// For tests: TRIVOX_UPDATE_URL replaces the API's address (…/repos/owner/name), TRIVOX_UPDATE_BUILD this copy's
// build number, and TRIVOX_GITHUB_TOKEN the token kept.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace update {

// a release's update.json
struct Manifest {
  int build = 0;
  std::string tag, commit;
  struct File {
    std::string name, sha256;  // (sha256 in lowercase hex)
    uint64_t size = 0;
  };
  std::vector<File> files;
  const File* find(const std::string& name) const;
  std::string label() const;  // "v0.2.0", or "build 123" when the tag is not a version
};
bool parseManifest(const std::string& text, Manifest& m, std::string& err);

int currentBuild();         // this copy's build number (0: not a CI build, so it never updates itself)
std::string releasesUrl();  // where the releases are, for people; empty when this copy has no repository to update from
std::string apiUrl();       // the repository in GitHub's API (https://api.github.com/repos/owner/name)
// a GitHub token as pasted (spaces around it trimmed): letters, digits and _ only, as GitHub makes them
bool tokenLooksRight(const std::string& token);
// keeping the token: false when it could not be written (an empty token removes it)
bool saveToken(const std::string& path, const std::string& token);
std::string loadToken(const std::string& path);  // (empty when there is none, or it can't be read)
const char* packageName();  // this platform's file in a release (nullptr: there is none)
bool supported();           // this copy updates itself: a numbered build, a repository, a package for this platform

enum class State {
  Off,          // not supported, or automatic updates are off and nothing was asked
  Idle,         // (before the first check)
  Checking,
  UpToDate,
  Downloading,
  Installed,    // (PC) the new version is on disk: the next start runs it
  Ready,        // (Android) the new APK is downloaded and checked: Install hands it to Android
  Installing,   // (Android) with Android's installer
  Manual,       // a newer version is out, but this copy can't replace itself (a folder it may not write)
  Failed,
};

struct Status {
  State state = State::Off;
  std::string release;  // the newer version, as a label
  float progress = 0;   // while downloading, 0..1
  std::string detail;   // what went wrong, or more about the state
  std::string pageUrl;  // the newer release's page
};

class Updater {
 public:
  static Updater& get();
  ~Updater();
  // Once, at start: where downloads are kept (the game's data folder), and how this copy was started (to start the
  // new version the same way). Tidies up after an update.
  void init(const std::string& dataDir, int argc, char** argv);
  // automatic checks (and, on Android, installing a downloaded update when the game starts) on or off
  void setEnabled(bool on);
  void checkNow();
  // the GitHub token, for a private repository (empty: none). setToken keeps it (and checks again); false when it
  // could not be kept. tokenHint shows which one is kept without showing it: "github_pat_…x1Yz".
  bool setToken(const std::string& token);
  bool hasToken();
  std::string tokenHint();
  void stop();  // before quitting: ends the checks and any download
  Status status();
  // what the title screen's button does: Android installs the downloaded APK; a PC asks to restart (the game then
  // quits, and relaunch() starts the new version)
  void act();
  bool restartAsked() const { return restartAsked_.load(); }
  void relaunch();  // after the game has shut down, if restartAsked(): run the new version in this one's place
  // trivox --update: one check, download and install, told on stdout. 0: updated, or up to date
  int runOnce();

 private:
  void loop();
  bool cycle();  // one check (and download and install): false when it failed
  void installApk();
  void setStatus(State s, const std::string& release, const std::string& detail);
  void say(const char* fmt, ...);
  std::string token();
  std::string dir_;            // <data>/update
  std::string tokenPath_;      // <data>/github-token
  std::string token_;          // (as kept there, read once)
  bool tokenLoaded_ = false;
  std::vector<std::string> args_;
  std::thread th_;
  std::mutex mu_;
  std::condition_variable cv_;
  bool enabled_ = false, checkAsked_ = false, installAsked_ = false, quit_ = false, inited_ = false;
  std::atomic<bool> cancel_{false}, restartAsked_{false};
  Status st_;
  int haveBuild_ = 0;   // the newest build installed or downloaded (the running one, or newer)
  int skipBuild_ = 0;   // a build that was installed but did not start: never installed again
  bool autoInstall_ = false;  // (Android) a downloaded update waits: install it once checks are on
  double installSince_ = 0;   // (Android) when it went to Android's installer
  bool cli_ = false;
};

}  // namespace update
