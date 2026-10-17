#include "MuContext.h"

#include <mupdf/fitz.h>

#include <QtGlobal>
#include <mutex>

namespace {
std::mutex g_locks[FZ_LOCK_MAX];
void lockFn(void*, int lock) { g_locks[lock].lock(); }
void unlockFn(void*, int lock) { g_locks[lock].unlock(); }
fz_locks_context g_lockCtx{nullptr, lockFn, unlockFn};
fz_context* g_base = nullptr;

void warningCb(void*, const char* message) { qDebug("mupdf: %s", message); }

struct ThreadCtx {
    fz_context* ctx = nullptr;
    ~ThreadCtx() {
        if (ctx && ctx != g_base) fz_drop_context(ctx);
    }
};
thread_local ThreadCtx t_ctx;
}

void MuContext::init()
{
    g_base = fz_new_context(nullptr, &g_lockCtx, 256u << 20);   // 256 MB resource store
    if (!g_base) qFatal("Cannot create MuPDF context");
    fz_register_document_handlers(g_base);
    fz_set_warning_callback(g_base, warningCb, nullptr);
    t_ctx.ctx = g_base;   // the UI thread uses the base context itself
}

fz_context* MuContext::get()
{
    if (!t_ctx.ctx) t_ctx.ctx = fz_clone_context(g_base);
    return t_ctx.ctx;
}
