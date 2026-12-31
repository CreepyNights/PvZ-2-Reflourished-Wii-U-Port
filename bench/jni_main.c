/* bench/java/Probe.java, in C, for bench/jni_guest.c */
#include "jni.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#define A(name) static void a_##name(JCall *j)
#define N(k) j->arg[k]
A(init) { jni_set(j->self, "count", N(0), 0); jni_set(j->self, "text", N(1), 1); }
A(many) {
    uint32_t len = 0, a = jni_array(JOBJ(N(9)), 'I', &len);
    uint32_t units = 0;
    for (const char *p = jni_text(JOBJ(N(8))); *p; p++) units += (*p & 0xc0) != 0x80;
    j->ret = N(0) + N(1) * 3 + N(2) * 5 + N(3) * 7 + N(4) * 11 + N(5) * 13 + (uint64_t)(int64_t)(bits2f32((uint32_t)N(6)) * 100) + (uint64_t)(int64_t)(bits2f64(N(7)) * 1000)
        + units * 17 + (uint64_t)((int64_t)lds32(a + 4) * 19) + N(10) * 23 + (uint64_t)(int64_t)(bits2f32((uint32_t)N(11)) * 10) + (uint64_t)(int64_t)(bits2f64(N(12)) * 10) + N(13) * 29;
}
A(not) { j->ret = !N(0); } A(minus) { j->ret = N(0) - 100; } A(upper) { j->ret = N(0) - 32; } A(twice) { j->ret = N(0) * 2; }
A(sum) { j->ret = N(0) + N(1); } A(product) { j->ret = N(0) * N(1); }
A(quarter) { j->ret = f2bits32(bits2f32((uint32_t)N(0)) / 4); } A(root) { j->ret = f2bits64(sqrt(bits2f64(N(0)))); }
A(join) { char s[200]; snprintf(s, sizeof s, "%s+%s", jni_text(JOBJ(N(0))), jni_text(JOBJ(N(1)))); j->ret = ADDR(jni_string(j->c, s)); }
A(base) { j->ret = ADDR(jni_string(j->c, "base")); } A(probe) { j->ret = ADDR(jni_string(j->c, "probe")); } A(seven) { j->ret = 7; }
A(fill) { uint32_t n, a = jni_array(JOBJ(N(0)), 'I', &n); for (uint32_t k = 0; k < n; k++) stu32(a + 4 * k, k * k + (uint32_t)jni_get(j->self, "count")); }
A(fail) { jni_throw(j->c, "java/lang/IllegalStateException", jni_text(JOBJ(N(0)))); }
A(back) { uint64_t r = 0; if ((uint32_t)N(0)) jni_run(j->c, "Probe", "twist", j->self, 1, j->arg, &r); j->ret = (uint32_t)N(0) ? r + 1 : 0; }
static const JAnswer answers[] = {
    { "Probe", "<init>", a_init }, { "Probe", "many", a_many }, { "Probe", "not", a_not }, { "Probe", "minus", a_minus }, { "Probe", "upper", a_upper }, { "Probe", "twice", a_twice },
    { "Probe", "sum", a_sum }, { "Probe", "product", a_product }, { "Probe", "quarter", a_quarter }, { "Probe", "root", a_root }, { "Probe", "join", a_join }, { "Base", "who", a_base },
    { "Probe", "who", a_probe }, { "Base", "seven", a_seven }, { "Probe", "fill", a_fill }, { "Probe", "fail", a_fail }, { "Probe", "back", a_back } };

int main(void) {
    if (!guest_place()) return 2;
    guest_construct("probe.so");
    Ctx c;
    guest_first(&c);
    jni_answers(answers, sizeof answers / sizeof *answers);
    jni_class("Probe", "Base");
    if (guest_run("JNI_OnLoad", 2, (uint64_t[]){ jni_vm(), 0 }) != 0x10006) return 3;
    for (int round = 0; round < 3; round++) {                    /* what one round leaves behind must not disturb the next */
        JObj *p = jni_new(&c, "Probe"), *k = ADDR(p) ? jni_keep(p) : 0;
        jni_set(p, "count", 5, 0); jni_set(p, "big", 0x123456789abcdefull, 0); jni_set(p, "half", f2bits32(0.5f), 0); jni_set(p, "third", f2bits64(1.0 / 3), 0);
        jni_set(p, "yes", 1, 0); jni_set(p, "small", (uint64_t)-3, 0); jni_set(p, "letter", 0xe9, 0); jni_set(p, "medium", (uint64_t)-30000, 0);
        jni_set(p, "text", ADDR(jni_string(&c, "campo")), 1);
        JObj *cls = JOBJ(guest_apply(&c, (uint32_t)ldu64((uint32_t)ldu64((uint32_t)jni_env()) + 8 * 6), 2, (uint64_t[]){ jni_env(), ADDR("Probe") }));
        jni_set(cls, "shared", 40, 0); jni_set(cls, "label", ADDR(jni_string(&c, "etiqueta")), 1);
        uint32_t zero = guest_symbol(0, "restart");
        if (zero) guest_apply(&c, zero, 0, 0);
        JObj *r = JOBJ(guest_apply(&c, jni_native("Probe", "run"), 3, (uint64_t[]){ jni_env(), ADDR(cls), ADDR(p) }));
        if (round == 2) fputs(jni_text(r), stdout);
        jni_drop(k);
    }
    /* before and after the "mod" replaces a function: victim(a, b) = 10a + b */
    uint64_t v[2] = { 3, 4 };
    unsigned before = (unsigned)guest_run("ask_victim", 2, v);
    guest_construct("hook.so");
    unsigned after = (unsigned)guest_run("ask_victim", 2, v);    /* f(a,b) = 2(10b+a) + f(a-1,b), f(0,b) = 20b: 86+84+82+80 */
    printf("replaced: %u %u\n", before, after);
    return before != 1000034 || after != 1000332;
}
