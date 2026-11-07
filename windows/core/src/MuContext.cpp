#include "MuContext.h"

#include <mutex>

namespace waddle {
namespace {

// Never destroyed: worker threads can still drop contexts during process exit.
std::mutex* const g_locks = new std::mutex[FZ_LOCK_MAX];

void lockFn(void*, int lock) { g_locks[lock].lock(); }
void unlockFn(void*, int lock) { g_locks[lock].unlock(); }

fz_locks_context g_lockContext{nullptr, lockFn, unlockFn};
fz_context* g_base = nullptr;
std::once_flag g_once;

constexpr size_t kStoreSize = 256u << 20;   // MuPDF's resource store: 256 MB

struct ThreadContext {
    fz_context* ctx = nullptr;
    ~ThreadContext()
    {
        if (ctx) fz_drop_context(ctx);
    }
};
thread_local ThreadContext t_context;

void createBase()
{
    g_base = fz_new_context(nullptr, &g_lockContext, kStoreSize);
    if (g_base) fz_register_document_handlers(g_base);
}

} // namespace

fz_context* muContext()
{
    if (!t_context.ctx) {
        std::call_once(g_once, createBase);
        if (!g_base) throw MuError("Cannot create the MuPDF context");
        // Every thread clones, so unlike on Linux no thread ever uses the base context.
        t_context.ctx = fz_clone_context(g_base);
        if (!t_context.ctx) throw MuError("Cannot clone the MuPDF context");
    }
    return t_context.ctx;
}

} // namespace waddle
