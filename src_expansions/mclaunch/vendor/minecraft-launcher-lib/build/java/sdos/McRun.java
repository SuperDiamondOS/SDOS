package sdos;

import java.lang.reflect.InvocationTargetException;

/** Starts Minecraft 1.6 and later: sdos.McRun MAIN-CLASS ARGUMENTS... It has a package because the classes without one are signed by Mojang. */
public class McRun {
    /** Java reads each picture through a temporary file. The games read hundreds of small ones, and a USB stick writes few files a second. */
    public static void settings() { javax.imageio.ImageIO.setUseCache(false); }

    public static void main(String[] a) throws Throwable {
        settings();
        try { Class.forName(a[0]).getMethod("main", String[].class).invoke(null, (Object) java.util.Arrays.copyOfRange(a, 1, a.length)); }
        catch (InvocationTargetException e) { throw e.getCause(); }
    }
}
