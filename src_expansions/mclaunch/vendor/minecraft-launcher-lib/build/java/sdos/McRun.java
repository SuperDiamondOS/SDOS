package sdos;

import java.lang.reflect.InvocationTargetException;

/** Starts Minecraft 1.6 and later: sdos.McRun MAIN-CLASS ARGUMENTS... It has a package because the classes without one are signed by Mojang. */
public class McRun {
    /** Java reads each picture through a temporary file. The games read hundreds of small ones, and a USB stick writes few files a second. */
    public static void settings() { javax.imageio.ImageIO.setUseCache(false); }

    /** With -Dsdos.sample=SECONDS: where the threads are, looked at 50 times a second and printed as "SMP" lines. */
    static void sample(int seconds) {
        java.util.Map<String, Integer> top = new java.util.HashMap<>(), own = new java.util.HashMap<>(), threads = new java.util.HashMap<>();
        long end = System.nanoTime() + seconds * 1000000000L; int all = 0;
        while (System.nanoTime() < end) {
            try { Thread.sleep(20); } catch (InterruptedException e) { return; }
            all++;
            for (java.util.Map.Entry<Thread, StackTraceElement[]> t : Thread.getAllStackTraces().entrySet()) {
                StackTraceElement[] s = t.getValue();
                if (s.length == 0 || t.getKey() == Thread.currentThread() || t.getKey().getState() != Thread.State.RUNNABLE) continue;
                threads.merge(t.getKey().getName(), 1, Integer::sum);
                if (!t.getKey().getName().equals("Render thread")) continue;
                top.merge(s[0].getClassName() + "." + s[0].getMethodName(), 1, Integer::sum);
                java.util.Set<String> seen = new java.util.HashSet<>();
                for (StackTraceElement e : s) if (seen.add(e.getClassName() + "." + e.getMethodName())) own.merge(e.getClassName() + "." + e.getMethodName(), 1, Integer::sum);
            }
        }
        print("threads", threads, all, 8); print("in", top, all, 14); print("under", own, all, 40);
    }
    private static void print(String what, java.util.Map<String, Integer> m, int all, int n) {
        StringBuilder b = new StringBuilder();
        m.entrySet().stream().sorted((x, y) -> y.getValue() - x.getValue()).limit(n).forEach(e -> b.append("SMP ").append(what).append(' ').append(e.getValue() * 100 / all).append("% ").append(e.getKey()).append('\n'));
        System.err.print(b);
    }

    public static void main(String[] a) throws Throwable {
        settings();
        int seconds = Integer.getInteger("sdos.sample", 0);
        if (seconds > 0) { Thread t = new Thread(() -> { for (;;) sample(seconds); }, "sampler"); t.setDaemon(true); t.setPriority(Thread.MAX_PRIORITY); t.start(); }
        try { Class.forName(a[0]).getMethod("main", String[].class).invoke(null, (Object) java.util.Arrays.copyOfRange(a, 1, a.length)); }
        catch (InvocationTargetException e) { throw e.getCause(); }
    }
}
