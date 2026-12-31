/* Like the mod: a library whose constructor replaces a function of another one. The body of
 * A64HookFunction must never run: the recompiler hands those calls to the runtime. */
extern int victim(int, int);
static int (*original)(int, int);
__attribute__((visibility("default"), noinline)) int A64HookFunction(void *f, void *by, void **old) { __asm__ volatile("" : : "r"(f), "r"(by)); *old = 0; return 0; }
static int instead(int a, int b) { return original(b, a) * 2 + (a > 0 ? victim(a - 1, b) : 0); }
__attribute__((constructor)) static void start(void) { A64HookFunction(victim, instead, (void **)&original); }
