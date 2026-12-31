import java.util.*;

/** What a real Java answers to bench/jni_guest.c; bench/jni_main.c holds the same answers in C. */
class Base {
    int seven() { return 7; }
    String who() { return "base"; }
}

class Probe extends Base {
    int count = 5;
    long big = 0x123456789abcdefL;
    float half = 0.5f;
    double third = 1.0 / 3;
    boolean yes = true;
    byte small = -3;
    char letter = '\u00e9';
    short medium = -30000;
    String text = "campo";
    static int shared = 40;
    static String label = "etiqueta";

    Probe() {}
    Probe(int n, String s) { count = n; text = s; }

    @Override String who() { return "probe"; }
    static long many(boolean z, byte b, char c, short s, int i, long l, float f, double d, String t, int[] a, int j, float g, double h, long m) {
        return (z ? 1 : 0) + b * 3 + c * 5 + s * 7 + i * 11L + l * 13 + (long) (f * 100) + (long) (d * 1000) + t.length() * 17 + a[1] * 19L + j * 23L + (long) (g * 10) + (long) (h * 10) + m * 29;
    }
    boolean not(boolean v) { return !v; }
    byte minus(byte v) { return (byte) (v - 100); }
    char upper(char v) { return (char) (v - 32); }
    short twice(short v) { return (short) (v * 2); }
    int sum(int a, int b) { return a + b; }
    long product(long a, long b) { return a * b; }
    float quarter(float v) { return v / 4; }
    double root(double v) { return Math.sqrt(v); }
    String join(String a, String b) { return a + "+" + b; }
    void fill(int[] a) { for (int k = 0; k < a.length; k++) a[k] = k * k + count; }
    void fail(String why) { throw new IllegalStateException(why); }
    int back(int n) { return n == 0 ? 0 : twist(n) + 1; }                /* Java -> native -> Java... */
    native int twist(int n);
    static native String run(Probe p);

    public static void main(String[] a) {
        System.load(a[0]);
        System.out.print(run(new Probe()));
    }
}
