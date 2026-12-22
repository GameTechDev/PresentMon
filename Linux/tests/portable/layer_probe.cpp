// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

// Portable runtime probe: loads a Vulkan layer shared object with dlopen and resolves the loader entry point.
// Built only by the portable preset (tests/portable/CMakeLists.txt). Run through the sysroot loader by
// scripts/portable/run-old-glibc-runtime-test.py.

#include <dlfcn.h>

#include <cstdio>

int main(int argc, char** argv)
{
	if (argc != 2) {
		std::fprintf(stderr, "usage: pmon_layer_probe <layer.so>\n");
		return 2;
	}
	void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
	if (handle == nullptr) {
		std::fprintf(stderr, "%s\n", dlerror());
		return 1;
	}
	void* entry = dlsym(handle, "vkNegotiateLoaderLayerInterfaceVersion");
	if (entry == nullptr) {
		std::fprintf(stderr, "%s\n", dlerror());
		return 1;
	}
	std::printf("layer ok\n");
	return 0;
}
