#include "update/archive.h"
#include <cstdlib>
#include <cstring>
#include <miniz.h>

bool archivePathSafe(const std::string& p) {
  if (p.empty() || p[0] == '/' || p.find('\\') != std::string::npos || p.find(':') != std::string::npos) return false;
  size_t start = 0;
  while (start <= p.size()) {
    size_t end = p.find('/', start);
    if (end == std::string::npos) end = p.size();
    std::string part = p.substr(start, end - start);
    if (part.empty() || part == "." || part == "..") return false;
    start = end + 1;
  }
  return true;
}

void stripTopFolder(std::vector<ArchiveEntry>& es) {
  if (es.empty()) return;
  size_t slash = es[0].path.find('/');
  if (slash == std::string::npos) return;
  std::string top = es[0].path.substr(0, slash + 1);
  for (auto& e : es)
    if (e.path.compare(0, top.size(), top) != 0 || e.path.size() == top.size()) return;
  for (auto& e : es) e.path = e.path.substr(top.size());
}

static bool add(std::vector<ArchiveEntry>& out, std::string path, const uint8_t* d, size_t n, bool exec, std::string& err) {
  while (path.compare(0, 2, "./") == 0) path = path.substr(2);
  if (!archivePathSafe(path)) {
    err = "the package has an unsafe path: " + path;
    return false;
  }
  ArchiveEntry e;
  e.path = path;
  e.data.assign(d, d + n);
  e.executable = exec;
  out.push_back(std::move(e));
  return true;
}

bool readZip(const uint8_t* d, size_t n, std::vector<ArchiveEntry>& out, std::string& err) {
  out.clear();
  mz_zip_archive zip;
  memset(&zip, 0, sizeof(zip));
  if (!mz_zip_reader_init_mem(&zip, d, n, 0)) {
    err = "the package is not a zip file";
    return false;
  }
  bool ok = true;
  mz_uint count = mz_zip_reader_get_num_files(&zip);
  for (mz_uint i = 0; i < count && ok; i++) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip, i, &st)) { err = "the package is damaged"; ok = false; break; }
    if (st.m_is_directory) continue;
    size_t size = 0;
    void* p = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);  // (checks each file's CRC)
    if (!p) { err = std::string("the package is damaged at ") + st.m_filename; ok = false; break; }
    bool exec = ((st.m_external_attr >> 16) & 0111) != 0;  // (Unix permissions, from zips made on Linux)
    ok = add(out, st.m_filename, (const uint8_t*)p, size, exec, err);
    mz_free(p);
  }
  mz_zip_reader_end(&zip);
  return ok;
}

bool gunzip(const uint8_t* d, size_t n, std::vector<uint8_t>& out, std::string& err, size_t maxOut) {
  out.clear();
  if (n < 18 || d[0] != 0x1f || d[1] != 0x8b || d[2] != 8) {
    err = "the package is not a gzip file";
    return false;
  }
  uint8_t flags = d[3];
  size_t p = 10;
  if (flags & 4) {  // FEXTRA
    if (p + 2 > n) { err = "the package is damaged"; return false; }
    p += 2 + (size_t)(d[p] | d[p + 1] << 8);
  }
  for (int bit : {8, 16})  // FNAME, FCOMMENT: zero-terminated
    if (flags & bit) {
      while (p < n && d[p]) p++;
      p++;
    }
  if (flags & 2) p += 2;  // FHCRC
  if (p + 8 > n) { err = "the package is damaged"; return false; }
  auto le32 = [](const uint8_t* q) { return (uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24; };
  uint32_t crc = le32(d + n - 8), size = le32(d + n - 4);
  if (size > maxOut) { err = "the package is too big"; return false; }
  out.resize(size);
  size_t got = tinfl_decompress_mem_to_mem(out.data(), out.size(), d + p, n - 8 - p, 0);  // (raw deflate)
  if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != size ||
      (uint32_t)mz_crc32(MZ_CRC32_INIT, out.data(), out.size()) != crc) {
    out.clear();
    err = "the package is damaged";
    return false;
  }
  return true;
}

static uint64_t tarNumber(const uint8_t* f, size_t len) {
  if (f[0] & 0x80) {  // base-256 (big files)
    uint64_t v = f[0] & 0x7f;
    for (size_t i = 1; i < len; i++) v = v << 8 | f[i];
    return v;
  }
  uint64_t v = 0;
  for (size_t i = 0; i < len && f[i]; i++)
    if (f[i] >= '0' && f[i] <= '7') v = v * 8 + (uint64_t)(f[i] - '0');
  return v;
}

static std::string tarString(const uint8_t* f, size_t len) {
  size_t k = 0;
  while (k < len && f[k]) k++;
  return std::string((const char*)f, k);
}

bool readTar(const uint8_t* d, size_t n, std::vector<ArchiveEntry>& out, std::string& err) {
  out.clear();
  std::string longName;  // from a GNU long-name entry or a pax header, for the entry after it
  size_t p = 0;
  while (p + 512 <= n) {
    const uint8_t* h = d + p;
    bool zero = true;
    for (int i = 0; i < 512 && zero; i++) zero = h[i] == 0;
    if (zero) return true;  // the end
    // the header's checksum: its bytes summed with the checksum field read as spaces
    uint64_t sum = 0;
    for (int i = 0; i < 512; i++) sum += (i >= 148 && i < 156) ? ' ' : h[i];
    if (sum != tarNumber(h + 148, 8)) { err = "the package is damaged"; return false; }
    std::string name = tarString(h, 100);
    if (memcmp(h + 257, "ustar", 5) == 0) {
      std::string prefix = tarString(h + 345, 155);
      if (!prefix.empty()) name = prefix + "/" + name;
    }
    uint64_t size = tarNumber(h + 124, 12), mode = tarNumber(h + 100, 8);
    char type = (char)h[156];
    p += 512;
    if (size > n - p) { err = "the package is cut short"; return false; }
    const uint8_t* data = d + p;
    if (type == 'L') {
      longName = tarString(data, (size_t)size);
    } else if (type == 'x') {
      // pax records: "LEN key=value\n"
      size_t q = 0;
      while (q < size) {
        size_t len = (size_t)atoll((const char*)data + q);
        if (len == 0 || q + len > size) break;
        std::string rec((const char*)data + q, len);
        size_t sp = rec.find(' '), eq = rec.find('=');
        if (sp != std::string::npos && eq != std::string::npos && rec.compare(sp + 1, eq - sp - 1, "path") == 0)
          longName = rec.substr(eq + 1, rec.size() - eq - 2);
        q += len;
      }
    } else if (type == 'g') {
      // (global pax header: nothing needed from it)
    } else {
      std::string path = longName.empty() ? name : longName;
      longName.clear();
      if (type == '0' || type == '\0' || type == '7') {
        if (!add(out, path, data, (size_t)size, (mode & 0111) != 0, err)) return false;
      }
      // folders, links and devices are skipped
    }
    p += (size_t)((size + 511) / 512 * 512);
  }
  return true;  // (an archive without its end blocks: what was there is whole)
}

bool readTarGz(const uint8_t* d, size_t n, std::vector<ArchiveEntry>& out, std::string& err) {
  std::vector<uint8_t> tar;
  if (!gunzip(d, n, tar, err)) return false;
  return readTar(tar.data(), tar.size(), out, err);
}
