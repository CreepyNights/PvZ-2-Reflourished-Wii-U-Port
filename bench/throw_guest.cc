/* C++ exceptions of every kind, as text. Built for Android and recompiled, it must say the same as built for this PC
 * (bench/throwtest.py). It prints nothing that depends on whose C++ library it is. */
#include <algorithm>
#include <array>
#include <exception>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPORT extern "C" __attribute__((visibility("default")))
#define KEEP __attribute__((noinline))

static char text[60000];
static size_t used;
static void say(const char *fmt, ...) {
    va_list v;
    va_start(v, fmt);
    used += (size_t)vsnprintf(text + used, sizeof text - used, fmt, v);
    va_end(v);
}
static volatile int zero;                                        /* what the compiler can not know */

struct Mark {                                                    /* says when it is destroyed */
    const char *name;
    int n;
    explicit Mark(const char *name, int n = 0) : name(name), n(n) { say("+%s%d ", name, n); }
    Mark(const Mark &m) : name(m.name), n(m.n + 100) { say("=%s%d ", name, n); }
    ~Mark() { say("-%s%d ", name, n); }
};

/* ---- by its class */
struct A { int a = 1; virtual ~A() { } virtual int who() const { return 1; } };
struct B { double b[2] = { 2.5, 3.5 }; virtual ~B() { } virtual int who() const { return 2; } };
struct C : A, B { int c = 4; int who() const override { return 3; } };
struct V1 : virtual A { int v = 5; };
struct V2 : virtual A { int v = 6; };
struct D : V1, V2 { int d = 7; int who() const override { return 8; } };
struct L : A { };
struct R : A { };
struct Two : L, R { };                                           /* which A? */
struct Hidden : private A { };
template <class T> struct Big { T v[40]; Big() { for (int k = 0; k < 40; k++) v[k] = (T)(k * 1.5); } };
enum class Color { red = 3 };
typedef int (*Fn)(int);
static int twice(int n) { return n * 2; }

KEEP static void throw_kind(int k) {
    static C c;
    static const char *s = "text";
    switch (k) {
    case 0: throw 42;
    case 1: throw 2.25;
    case 2: throw s;
    case 3: throw C();
    case 4: throw D();
    case 5: throw Two();
    case 6: throw Hidden();
    case 7: throw &c;
    case 8: throw (const C *)&c;
    case 9: throw nullptr;
    case 10: throw Big<double>();
    case 11: throw Color::red;
    case 12: throw (Fn)twice;
    case 13: throw std::string("a string that is longer than what fits inside of it");
    case 14: throw 5ull;
    case 15: throw L();
    case 16: throw (int C::*)&C::c;
    case 17: throw std::unique_ptr<int>(new int(17));
    case 18: throw &s;
    case 19: throw 'x';
    }
}
static void kinds() {
    for (int k = 0; k < 21; k++) {
        try { throw_kind(k); say("nothing"); }
        catch (int n) { say("int %d", n); }
        catch (double d) { say("double %g", d); }
        catch (const char *s) { say("text %s", s); }
        catch (B &b) { say("B %d %g", b.who(), b.b[1]); }
        catch (V2 &v) { say("V2 %d %d %d", v.v, v.a, v.who()); }
        catch (A &a) { say("A %d %d", a.a, a.who()); }
        catch (B *b) { say("B* %d %g", b ? b->who() : 0, b ? b->b[0] : 0); }
        catch (const B *b) { say("const B* %d %g", b ? b->who() : 0, b ? b->b[0] : 0); }
        catch (const Big<double> &b) { say("Big %g %g", b.v[1], b.v[39]); }
        catch (Color c) { say("Color %d", (int)c); }
        catch (Fn f) { say("function %d", f(21)); }
        catch (const std::string &s) { say("string %d %s", (int)s.size(), s.c_str()); }
        catch (int C::*p) { C c; say("member %d", c.*p); }
        catch (std::unique_ptr<int> &p) { say("unique %d", *p); }
        catch (const void *p) { say("pointer %d", p != 0); }
        catch (...) { say("something"); }
        say("; ");
    }
    say("\n");
}

/* ---- what is destroyed on the way, and in what order */
KEEP static void deep(int n) {
    Mark m("d", n);
    if (!n) throw C();
    deep(n - 1 + zero);
    say("never ");
}
KEEP static void cleanups() {
    Mark a("a");
    try {
        Mark b("b");
        try { Mark c("c"); deep(2); }
        catch (int) { say("wrong "); }
        catch (B &x) { Mark e("e"); say("B%d ", x.who()); throw; }
    } catch (A &x) { say("A%d ", x.who()); }
    say("end ");
}
struct Fails {                                                   /* the constructor of the nth fails */
    static int left;
    Mark m;
    Fails() : m("f", left) { if (!left--) throw std::runtime_error("no more"); }
};
int Fails::left;
struct Holder { Mark first; Fails many[3]; Mark last; Holder() : first("h1"), last("h2") { } };
struct Tried {
    Mark m;
    Fails f;
    Tried() try : m("t") { say("made "); } catch (std::exception &) { say("not made "); }
};
static void half_made() {
    for (int n = 1; n < 5; n += 2) {
        Fails::left = n;
        try { Holder h; say("whole "); } catch (std::runtime_error &) { say("runtime_error"); }
        say("; ");
    }
    Fails::left = 2;
    try { std::unique_ptr<Fails[]> p(new Fails[4]); say("whole "); } catch (std::exception &) { say("exception"); }
    say("; ");
    Fails::left = 0;
    try { Tried t; say("whole "); } catch (std::exception &) { say("again; "); }
    static int alive;
    struct One { One() { if (alive == 3) throw 4; alive++; } One(const One &) { alive++; } ~One() { alive--; } };
    try { std::vector<One> v(5); say("whole "); } catch (int) { say("vector, %d left; ", alive); }
    for (int k = 0; k < 3; k++) {
        try { static int once = (k < 2 ? throw k : 9); say("static %d ", once); } catch (int n) { say("not yet %d ", n); }
    }
    say("\n");
}

/* ---- one inside another */
struct Quiet { ~Quiet() { try { Mark m("q"); throw 1.5f; } catch (float f) { say("f%g u%d ", f, std::uncaught_exception()); } } };
KEEP static void quiet(int n) { Quiet q; if (n) throw n; }
static void nested() {
    try { quiet(7); } catch (int n) { say("int %d u%d; ", n, std::uncaught_exception()); }
    try { try { throw C(); } catch (B &) { throw std::string("other"); } } catch (std::string &s) { say("%s; ", s.c_str()); }
    try {
        try { throw 1; } catch (int a) {
            try { throw 2; } catch (int b) { say("%d %d ", a, b); }
            throw;
        }
    } catch (int a) { say("%d; ", a); }
    try { try { throw D(); } catch (V1 &v) { v.a = 77; throw; } } catch (A &a) { say("changed %d; ", a.a); }
    try { try { throw D(); } catch (V1 v) { v.a = 77; throw; } } catch (A &a) { say("not changed %d", a.a); }
    say("\n");
}

/* ---- exceptions that are kept */
struct Tagged : std::runtime_error { int tag; explicit Tagged(int t) : std::runtime_error("tagged"), tag(t) { } };
KEEP static std::exception_ptr keep_one(int n) { try { throw Tagged(n); } catch (...) { return std::current_exception(); } }
static void unwrap(const std::exception &e) {
    say("%s < ", e.what());
    try { std::rethrow_if_nested(e); } catch (const std::exception &in) { unwrap(in); }
}
static void kept() {
    std::exception_ptr p = keep_one(12), q = p, none;
    for (int k = 0; k < 3; k++) try { Mark m("k", k); std::rethrow_exception(k == 1 ? q : p); } catch (Tagged &t) { say("tag %d ", t.tag++); }
    say("%d %d; ", p == q, !none);
    p = std::make_exception_ptr(D());
    try { std::rethrow_exception(p); } catch (V2 &v) { say("V2 %d; ", v.v); }
    try { try { std::rethrow_exception(p); } catch (A &) { throw; } } catch (D &d) { say("D %d; ", d.d); }
    try { try { try { throw std::logic_error("inner"); } catch (...) { std::throw_with_nested(std::runtime_error("middle")); } }
          catch (...) { std::throw_with_nested(std::out_of_range("outer")); } } catch (const std::exception &e) { unwrap(e); }
    std::exception_ptr far;
    std::thread([&] { far = keep_one(99); }).join();
    try { std::rethrow_exception(far); } catch (Tagged &t) { say("; from a thread %d", t.tag); }
    std::promise<int> pr;
    std::future<int> fu = pr.get_future();
    std::thread th([&] { try { throw Tagged(5); } catch (...) { pr.set_exception(std::current_exception()); } });
    try { say(" %d", fu.get()); } catch (Tagged &t) { say(" promise %d", t.tag); }
    th.join();
    try { std::async(std::launch::async, [](int n) -> int { throw n; }, 31).get(); } catch (int n) { say(" async %d", n); }
    say("\n");
}

/* ---- thrown by the library */
struct Base2 { virtual ~Base2() { } };
struct Other : Base2 { };
static void library() {
    std::vector<int> v(3);
    std::map<std::string, int> m;
    std::string s = "abc";
    Base2 plain;
    const std::function<void()> all[] = {
        [&] { v.at(3); }, [&] { m.at("x"); }, [&] { s.substr(9); }, [&] { say("%d ", std::stoi("12z")); std::stoi("z"); }, [&] { std::stoi("99999999999999"); },
        [&] { v.resize((size_t)-1 / 2); }, [&] { operator delete(operator new((size_t)1 << 46)); }, [&] { dynamic_cast<Other &>(plain); },
        [&] { std::function<void()> f; f(); }, [&] { std::shared_ptr<int> p(std::weak_ptr<int>{}); }, [&] { Base2 *none = zero ? &plain : 0; (void)typeid(*none); },
        [&] { throw std::system_error(std::make_error_code(std::errc::io_error)); }, [&] { char *volatile none = new (std::nothrow) char[(size_t)1 << (46 + zero)]; say("%d ", !none); } };
    for (const auto &f : all) {
        try { f(); say("fine"); }
        catch (std::out_of_range &) { say("out_of_range"); }
        catch (std::invalid_argument &) { say("invalid_argument"); }
        catch (std::length_error &) { say("length_error"); }
        catch (std::bad_alloc &) { say("bad_alloc"); }
        catch (std::bad_cast &) { say("bad_cast"); }
        catch (std::bad_typeid &) { say("bad_typeid"); }
        catch (std::bad_function_call &) { say("bad_function_call"); }
        catch (std::bad_weak_ptr &) { say("bad_weak_ptr"); }
        catch (std::system_error &e) { say("system_error %d", e.code().value()); }
        catch (std::exception &) { say("exception"); }
        say("; ");
    }
    say("\n");
}

/* ---- through functions of C, which call back */
static int compare(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    if (x == 13 || y == 13) throw std::make_pair(13, 'q');
    return x < y ? -1 : x > y;
}
static int tries;
static void callbacks() {
    int v[] = { 5, 3, 13, 1, 9 }, w[] = { 5, 3, 12, 1, 9 };
    try { Mark m("s"); qsort(w, 5, sizeof *w, compare); say("sorted %d %d ", w[0], w[4]); qsort(v, 5, sizeof *v, compare); say("no "); }
    catch (std::pair<int, char> &p) { say("pair %d %c; ", p.first, p.second); }
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    try { pthread_once(&once, [] { throw 2.5f; }); say("no "); } catch (float f) { say("once %g; ", f); }
    std::once_flag flag;
    for (int k = 0; k < 4; k++) try { std::call_once(flag, [] { Mark m("o", tries); if (tries++ < 2) throw tries; }); say("done "); } catch (int n) { say("not %d ", n); }
    std::vector<int> many(200);
    for (int k = 0; k < 200; k++) many[(size_t)k] = k * 37 % 200;
    try { std::sort(many.begin(), many.end(), [](int a, int b) { if (a == 150 && b < 20) throw a; return a < b; }); say("sorted"); } catch (int n) { say("sort %d", n); }
    say("\n");
}

/* ---- what the registers held has to be there again */
KEEP static double work(int n, double x) { if (n % 7 == 3) throw n; return sqrt(x + n); }
KEEP static void registers() {
    long a = 1, b = 2, c = 3, d = 4, e = 5, caught = 0;
    double p = 0.5, q = 1.5, r = 2.5, s = 3.5, t = 0;
    float u = 1;
    for (int k = 0; k < 40; k++) {
        a += b ^ k; b = b * 3 + c; c -= d; d ^= a >> 2; e = e * 5 + k;
        try { t += work(k, p); u *= 1.25f; p += q * 0.25; }
        catch (int n) { caught += n * (a & 15); q += r / 8; r = s - u * 1e-3; s += 0.125; }
    }
    say("%ld %ld %ld %ld %ld %ld %.6f %.6f %.6f %.6f %.6f %.3f\n", a, b, c, d, e, caught, p, q, r, s, t, (double)u);
}
KEEP static int arrays(int n) {                                  /* a stack that is not of a fixed size */
    volatile char *room = (volatile char *)__builtin_alloca((size_t)n * 16 + 16);
    int sum = 0;
    for (int k = 0; k < n; k++) room[k * 16] = (char)k;
    std::array<int, 64> mine;
    mine.fill(n);
    try { Mark m("r", n); if (n % 2 == 0) throw mine; if (n > 1) sum += arrays(n - 1); }
    catch (std::array<int, 64> &x) { sum += x[63] * 1000; if (n > 2) sum += arrays(n - 1); }
    for (int k = 0; k < n; k++) sum += room[k * 16];
    return sum + mine[5];
}
KEEP static int recursion(int n, int *gone) {
    struct Count { int *g; ~Count() { ++*g; } } count = { gone };
    if (!n) throw 1000;
    return recursion(n - 1, gone) + 1;
}
static void stacks() {
    say("%d ", arrays(7));
    int gone = 0;
    try { say("%d ", recursion(2000, &gone)); } catch (int n) { say("%d after %d\n", n, gone); }
}

/* ---- the other way out of a function, into one that also catches */
static jmp_buf spot;
KEEP static int leaves(int n) { if (n % 3 == 1) longjmp(spot, n + 10); if (n % 3 == 2) throw n; return n * n; }
KEEP static void jumps() {
    Mark m("j");
    std::string s = "still ";
    volatile int round = 0, sum = 0;
    if (setjmp(spot)) say("back "); else say("first ");
    while (round < 9) {
        const int n = round;
        round = n + 1;
        try { sum = sum + leaves(n); say("%d ", sum); } catch (int x) { say("caught %d ", x); s += "x"; }
    }
    say("%s\n", s.c_str());
}

/* ---- what a function promises */
#if __cplusplus < 201703L
KEEP static void promise(int k) throw(int, std::bad_exception, A) { Mark m("p", k); throw_kind(k); }
static void none() { throw 8; }
static void unlike() { throw std::string("not that either"); }
static void promises() {
    for (int k = 0; k < 6; k++) {
        std::set_unexpected(k == 4 ? unlike : none);
        try { promise(k); } catch (int n) { say("int %d", n); } catch (A &a) { say("A %d", a.who()); } catch (std::bad_exception &) { say("bad_exception"); } catch (...) { say("something"); }
        say("; ");
    }
    say("\n");
}
#else
static void promises() { }
#endif

/* ---- many threads at once */
KEEP static int thrower(int id, int n) {
    Mark *none = 0;
    std::vector<int> v((size_t)(n % 50 + 1), id);
    if (n % 3 == 0) throw id * 1000 + n;
    if (n % 3 == 1) throw std::runtime_error(std::to_string(id * 7 + n));
    return v[0] + (none != 0);
}
static void threads() {
    long sums[4] = { 0 };
    std::vector<std::thread> all;
    for (int id = 0; id < 4; id++) all.emplace_back([id, &sums] {
        long sum = 0;
        for (int n = 0; n < 600; n++) {
            try { try { sum += thrower(id, n); } catch (std::exception &) { throw; } }
            catch (int x) { sum += x; }
            catch (std::exception &e) { sum += atoi(e.what()) * 3; }
        }
        sums[id] = sum;
    });
    for (auto &t : all) t.join();
    say("%ld %ld %ld %ld\n", sums[0], sums[1], sums[2], sums[3]);
}

EXPORT const char *throw_test(void) {
    void (*const all[])() = { kinds, cleanups, half_made, nested, kept, library, callbacks, registers, stacks, jumps, promises, threads };
    for (auto f : all) f();
    say("the end\n");
    return text;
}
/* the ends that nothing comes back from: 0 nobody catches it, 1 a function that promised nothing would leave it, 2 throw; with nothing to throw */
KEEP static void sworn(int k) noexcept { throw_kind(k); }
EXPORT void throw_end(int how) {
    Mark m("m");
    if (how == 0) try { throw std::runtime_error("nobody wants me"); } catch (int) { say("wrong "); }
    if (how == 1) try { sworn(3); } catch (...) { say("wrong "); }
    if (how == 2) throw;
}
#ifdef MAIN
int main() { fputs(throw_test(), stdout); }
#endif
