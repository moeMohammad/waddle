#pragma once
#include <mupdf/fitz.h>
#include <stdexcept>

// MuPDF reports errors with setjmp/longjmp (fz_try / fz_always / fz_catch).
// Rules for code inside fz_try:
//  - never return/break/goto out of the block,
//  - never construct C++ objects with destructors in it,
//  - locals assigned inside and read afterwards must be volatile.
// Errors are converted to MuError in fz_catch and caught at the Qt boundary.
struct MuError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Usage: MU_TRY(ctx, page = fz_load_page(ctx, doc, n));
#define MU_TRY(ctx, ...)                                         \
    do {                                                         \
        fz_try(ctx) { __VA_ARGS__; }                             \
        fz_catch(ctx) { throw MuError(fz_caught_message(ctx)); } \
    } while (0)
