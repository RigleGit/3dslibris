// The few fitz runtime calls that MuPDF's bidi code makes, so that host tests
// can link it without libmupdf. Nothing here ever throws: running out of
// memory aborts.

#include "mupdf/fitz.h"

#include <stdlib.h>

static fz_jmp_buf g_env;

fz_jmp_buf *fz_push_try(fz_context *ctx) { (void)ctx; return &g_env; }
int fz_do_try(fz_context *ctx) { (void)ctx; return 1; }
int fz_do_always(fz_context *ctx) { (void)ctx; return 1; }
int fz_do_catch(fz_context *ctx) { (void)ctx; return 0; }
void fz_var_imp(void *var) { (void)var; }
void fz_rethrow(fz_context *ctx) { (void)ctx; abort(); }
void fz_warn(fz_context *ctx, const char *fmt, ...) { (void)ctx; (void)fmt; }

void *fz_malloc(fz_context *ctx, size_t size)
{
	void *p = malloc(size);
	(void)ctx;
	if (!p && size)
		abort();
	return p;
}

void fz_free(fz_context *ctx, void *p)
{
	(void)ctx;
	free(p);
}
