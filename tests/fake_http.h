#pragma once
// A tiny HTTP server on 127.0.0.1 for the tests (a stand-in for the AI server a player runs): each request's path and
// body go to answer, whose text is the whole response body (status 200 unless it sets another).
#include <functional>
#include <memory>
#include <string>

class FakeHttp {
 public:
  using Answer = std::function<std::string(const std::string& path, const std::string& body, int& status)>;
  explicit FakeHttp(Answer answer);
  ~FakeHttp();
  int port() const;      // 0: it could not listen
  int requests() const;  // answered so far

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};
