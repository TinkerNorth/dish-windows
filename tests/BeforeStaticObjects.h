// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// DISH_BEFORE_STATIC_OBJECTS(function) has `function` called before any static object of the
// executable is made, so a static object inside it also outlives them all.
//
// The C runtime runs .CRT$XCT before .CRT$XCU, where the compiler puts static objects. Putting a
// file first on the link line is no substitute: an incremental link keeps the order it had. And
// without /include an optimising linker drops the entry, and with it the call, without a word.

#pragma once

#define DISH_BEFORE_STATIC_OBJECTS(function)                                                       \
    __pragma(section(".CRT$XCT", read));                                                           \
    extern "C" __declspec(allocate(".CRT$XCT")) void(__cdecl* const function##Entry)() =           \
        &function;                                                                                 \
    __pragma(comment(linker, "/include:" #function "Entry"))
