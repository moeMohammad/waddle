#pragma once

#include <mupdf/fitz.h>

#include <stdexcept>

namespace waddle {

// The calling thread's own MuPDF context. A context must never move between threads.
fz_context* muContext();

// MuPDF reports errors with setjmp/longjmp (fz_try / fz_always / fz_catch).
// Rules for code inside fz_try:
//  - never return/break/goto out of the block,
//  - an object with a destructor made in the block must be gone before the next MuPDF call,
//    because longjmp skips destructors. Declare it before the block otherwise,
//  - locals assigned inside and read afterwards must be volatile.
// Errors are converted to MuError in fz_catch and caught at the C API boundary.
struct MuError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

} // namespace waddle

// Usage: MU_TRY(ctx, page = fz_load_page(ctx, doc, n));
#define MU_TRY(ctx, ...)                                                  \
    do {                                                                  \
        fz_try(ctx) { __VA_ARGS__; }                                      \
        fz_catch(ctx) { throw waddle::MuError(fz_caught_message(ctx)); }  \
    } while (0)
