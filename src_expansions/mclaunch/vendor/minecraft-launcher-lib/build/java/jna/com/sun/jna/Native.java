package com.sun.jna;

/** In the place of JNA's own class: SDOS has no libraries of Linux, so there is nothing to call. Minecraft 26 asks
 *  for getLastError() to see that JNA works, and does without the rest (the narrator, details of the computer). */
public final class Native {
    private Native() { }
    private static UnsatisfiedLinkError none() { return new UnsatisfiedLinkError("SDOS has no libraries for JNA"); }
    public static int getLastError() { return 0; }
    public static void setLastError(int code) { }
    public static boolean isProtected() { return false; }
    public static void setProtected(boolean on) { }
    public static <T extends Library> T load(Class<T> c) { throw none(); }
    public static <T extends Library> T load(Class<T> c, java.util.Map<String, ?> options) { throw none(); }
    public static <T extends Library> T load(String name, Class<T> c) { throw none(); }
    public static <T extends Library> T load(String name, Class<T> c, java.util.Map<String, ?> options) { throw none(); }
    public static <T> T loadLibrary(Class<T> c) { throw none(); }
    public static <T> T loadLibrary(String name, Class<T> c) { throw none(); }
    public static <T> T loadLibrary(String name, Class<T> c, java.util.Map<String, ?> options) { throw none(); }
    public static void register(String name) { throw none(); }
    public static void register(Class<?> c, String name) { throw none(); }
}
