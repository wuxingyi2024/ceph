// -*- mode:C++; tab-width:8; c-basic-offset:2; indent-tabs-mode:t -*-
// vim: ts=8 sw=2 smarttab

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include "include/buffer.h"
#include "include/rados/librados.hpp"

namespace {

void fail(const std::string& what, int r)
{
  std::cerr << what << " failed: " << r;
  if (r < 0) {
    std::cerr << " (" << std::strerror(-r) << ")";
  }
  std::cerr << std::endl;
  std::exit(1);
}

void require(int r, const std::string& what)
{
  if (r < 0) {
    fail(what, r);
  }
}

void expect(bool cond, const std::string& what)
{
  if (!cond) {
    std::cerr << what << std::endl;
    std::exit(2);
  }
}

std::string read_all(librados::IoCtx& ioctx, const std::string& oid, size_t len)
{
  ceph::bufferlist bl;
  int r = ioctx.read(oid, bl, len, 0);
  require(r, "read");
  expect(static_cast<size_t>(r) == len, "short read");
  expect(bl.length() == len, "buffer length mismatch");
  return std::string(bl.c_str(), bl.length());
}

void verify_zero_read(librados::IoCtx& ioctx, const std::string& oid, size_t len)
{
  auto data = read_all(ioctx, oid, len);
  expect(data == std::string(len, '\0'), "object is not all zero");
}

void verify_size(librados::IoCtx& ioctx, const std::string& oid, uint64_t expected)
{
  uint64_t size = 0;
  time_t mtime = 0;
  require(ioctx.stat(oid, &size, &mtime), "stat");
  expect(size == expected, "object size mismatch");
}

}  // anonymous namespace

int main(int argc, const char** argv)
{
  if (argc < 2 || argc > 4) {
    std::cerr << "usage: " << argv[0]
              << " <prepare|verify|cleanup> [pool] [oid]" << std::endl;
    return 1;
  }

  const std::string phase = argv[1];
  const std::string pool = argc >= 3 ? argv[2] : "ztest";
  const std::string oid = argc >= 4 ? argv[3] : "zero-map-restart";

  librados::Rados cluster;
  require(cluster.init("admin"), "init");
  require(cluster.conf_read_file(nullptr), "conf_read_file");
  cluster.conf_parse_env(nullptr);
  require(cluster.connect(), "connect");

  librados::IoCtx ioctx;
  require(cluster.ioctx_create(pool.c_str(), ioctx), "ioctx_create");

  if (phase == "prepare") {
    ceph::bufferlist bl;
    bl.append(std::string(8192, 'A'));
    require(ioctx.write_full(oid, bl), "write_full");

    librados::ObjectWriteOperation zero_op;
    zero_op.zero(0, 8192);
    require(ioctx.operate(oid, &zero_op), "zero");

    verify_size(ioctx, oid, 8192);
    verify_zero_read(ioctx, oid, 8192);
    std::cout << "prepare_ok=true" << std::endl;
  } else if (phase == "verify") {
    verify_size(ioctx, oid, 8192);
    verify_zero_read(ioctx, oid, 8192);

    librados::ObjectWriteOperation patch_op;
    ceph::bufferlist patch;
    patch.append("BBBB", 4);
    patch_op.write(4096, patch);
    require(ioctx.operate(oid, &patch_op), "patch write");

    verify_size(ioctx, oid, 8192);
    const auto data = read_all(ioctx, oid, 8192);
    expect(data.substr(0, 4096) == std::string(4096, '\0'),
           "prefix is not zero after restart patch");
    expect(data.substr(4096, 4) == "BBBB",
           "middle patch mismatch after restart");
    expect(data.substr(4100) == std::string(8192 - 4100, '\0'),
           "tail is not zero after restart patch");
    std::cout << "verify_ok=true" << std::endl;
  } else if (phase == "cleanup") {
    int r = ioctx.remove(oid);
    if (r < 0 && r != -ENOENT) {
      fail("remove", r);
    }
    std::cout << "cleanup_ok=true" << std::endl;
  } else {
    std::cerr << "unknown phase: " << phase << std::endl;
    return 1;
  }

  ioctx.close();
  cluster.shutdown();
  return 0;
}
