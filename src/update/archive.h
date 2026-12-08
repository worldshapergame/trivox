#pragma once
// Reading the release packages the PC versions update from: the Windows .zip and the Linux .tar.gz (gzip and tar
// read here, deflate by miniz). Only regular files are read; links and folders are skipped.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct ArchiveEntry {
  std::string path;  // '/'-separated, relative
  std::vector<uint8_t> data;
  bool executable = false;
};

// false, with why, for a damaged archive or one with a path that would leave the folder it is unpacked in
bool readZip(const uint8_t* d, size_t n, std::vector<ArchiveEntry>& out, std::string& err);
bool readTarGz(const uint8_t* d, size_t n, std::vector<ArchiveEntry>& out, std::string& err);
bool readTar(const uint8_t* d, size_t n, std::vector<ArchiveEntry>& out, std::string& err);
bool gunzip(const uint8_t* d, size_t n, std::vector<uint8_t>& out, std::string& err, size_t maxOut = 1u << 30);

// a path that stays inside the folder it is unpacked in: relative, no "..", no drive letters or backslashes
bool archivePathSafe(const std::string& p);
// "trivox-linux-x86_64/trivox" -> "trivox", when every entry is in the same top folder
void stripTopFolder(std::vector<ArchiveEntry>& entries);
