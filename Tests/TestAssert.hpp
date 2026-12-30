/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host Verification Suite
 * Module: Tests
 * File:   TestAssert.hpp
 *
 * Keeps `assert(...)` active in Release (`-DNDEBUG`) test builds so test
 * invariants remain enforced across both Debug and Release configurations.
 */

#pragma once

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
