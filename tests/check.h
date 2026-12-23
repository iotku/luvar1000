#pragma once
#include <cstdio>
#include <cstdlib>
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); std::exit(1); } } while (0)
#define CHECK_THROWS(expr, type) do { bool ok_ = false; try { (void)(expr); } catch (const type&) { ok_ = true; } \
    if (!ok_) { std::fprintf(stderr, "%s:%d: expected " #type " from: %s\n", __FILE__, __LINE__, #expr); std::exit(1); } } while (0)
