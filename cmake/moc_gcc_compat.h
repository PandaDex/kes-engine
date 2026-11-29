// Force-included into MOC on GCC/Clang: its CompilerSpecific.inl redefines __cpuidex, _xgetbv
// and aligned_alloc, which the toolchain already provides. Include the real ones, rename MOC's.
#pragma once
#include <cpuid.h>
#include <immintrin.h>
#include <malloc.h>
#include <mm_malloc.h>
#include <stdlib.h>
#include <string.h>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

#undef __cpuidex
#undef _xgetbv
#define __cpuidex kes_moc_cpuidex
#define _xgetbv kes_moc_xgetbv
#define aligned_alloc kes_moc_aligned_alloc
#define aligned_free kes_moc_aligned_free
