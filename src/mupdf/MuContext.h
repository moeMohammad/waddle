#pragma once

struct fz_context;

// MuPDF requires one fz_context per thread, cloned from a base context that
// was created with locking callbacks. get() lazily clones one per thread.
namespace MuContext {
void init();           // once, from main(), on the UI thread
fz_context* get();     // from any thread
}
