package sdos;

import java.lang.reflect.InvocationTargetException;

/** Starts Minecraft 1.6 and later: sdos.McRun MAIN-CLASS ARGUMENTS... It has a package because the classes without one are signed by Mojang. */
public class McRun {
    /** Java reads each picture through a temporary file. The games read hundreds of small ones, and a USB stick writes few files a second. */
    public static void settings() { javax.imageio.ImageIO.setUseCache(false); 
        try { Class.forName("sdos.McSound").getDeclaredMethod("install").invoke(null); } catch (ReflectiveOperationException e) { /* not in the one for Java 25 */ } }

    /** With -Dsdos.sample=SECONDS: where the threads are, looked at 50 times a second and printed as "SMP" lines.
     *  Drawing ("Render thread", before 1.15 "Client thread") and the world ("Server thread") are shown in detail,
     *  also while they wait. "late" is time in which not even this thread ran: the collector, or other work. */
    static void sample(int seconds) {
        java.util.Map<String, Integer> threads = new java.util.HashMap<>();
        java.util.Map<String, java.util.Map<String, Integer>> in = new java.util.TreeMap<>(), under = new java.util.TreeMap<>();
        long end = System.nanoTime() + seconds * 1000000000L, late = 0, worst = 0; int all = 0;
        while (System.nanoTime() < end) {
            long t0 = System.nanoTime();
            try { Thread.sleep(20); } catch (InterruptedException e) { return; }
            long over = (System.nanoTime() - t0) / 1000000 - 20; if (over > 20) late += over; worst = Math.max(worst, over);
            all++;
            for (java.util.Map.Entry<Thread, StackTraceElement[]> t : Thread.getAllStackTraces().entrySet()) {
                StackTraceElement[] s = t.getValue(); String name = t.getKey().getName();
                if (s.length == 0 || t.getKey() == Thread.currentThread()) continue;
                Thread.State state = t.getKey().getState();
                if (state == Thread.State.RUNNABLE) threads.merge(name, 1, Integer::sum);
                String k = name.equals("Render thread") || name.equals("Client thread") ? "draw" : name.equals("Server thread") ? "world" : null;
                if (k == null) continue;
                in.computeIfAbsent(k, x -> new java.util.HashMap<>()).merge(state + " " + s[0].getClassName() + "." + s[0].getMethodName(), 1, Integer::sum);
                java.util.Map<String, Integer> u = under.computeIfAbsent(k, x -> new java.util.HashMap<>());
                java.util.Set<String> seen = new java.util.HashSet<>();
                for (StackTraceElement e : s) if (seen.add(e.getClassName() + "." + e.getMethodName())) u.merge(e.getClassName() + "." + e.getMethodName(), 1, Integer::sum);
            }
        }
        System.err.print("SMP looks " + all + " late " + late + " ms, at most " + worst + " ms, memory " + (Runtime.getRuntime().totalMemory() - Runtime.getRuntime().freeMemory() >> 20) + " of " + (Runtime.getRuntime().maxMemory() >> 20) + " MiB\n");
        print("threads", threads, all, 10);
        for (String k : in.keySet()) { print(k + " in", in.get(k), all, 12); print(k + " under", under.get(k), all, 36); }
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
