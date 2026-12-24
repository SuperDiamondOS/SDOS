import java.awt.*;
import java.awt.image.BufferedImage;
import java.lang.invoke.MethodHandles;
import java.lang.reflect.*;
import java.util.*;
import jdk.internal.org.objectweb.asm.ClassWriter;
import jdk.internal.org.objectweb.asm.MethodVisitor;
import static jdk.internal.org.objectweb.asm.Opcodes.*;

/**
 * Starts Minecraft versions before 1.6: McStart NAME SESSION WIDTHxHEIGHT HOME-FOLDER.
 *
 * They were applets, or programs with an AWT window around the game. Mojang's launchwrapper
 * makes such an applet, but it needs Java 8 and a desktop with AWT windows. This class makes
 * the game's own object directly, with a canvas that only has a size: LWJGL opens the window.
 */
public class McStart {
    static class Screen extends Canvas {
        final int w, h;
        Screen(int w, int h) { this.w = w; this.h = h; }
        @Override public int getWidth() { return w; }
        @Override public int getHeight() { return h; }
        @Override public Dimension getSize() { return new Dimension(w, h); }
        @Override public boolean isDisplayable() { return true; }
        @Override public boolean isVisible() { return true; }
        @Override public boolean isShowing() { return true; }
        @Override public boolean hasFocus() { return true; }
        @Override public Point getLocationOnScreen() { return new Point(0, 0); }
        @Override public Graphics getGraphics() { return new BufferedImage(w, h, BufferedImage.TYPE_INT_RGB).createGraphics(); }
    }

    /** The game calls this through its one abstract method when it has crashed. */
    public static void crashed(Object report) {
        System.err.println("Minecraft has crashed: " + report);
        try {
            for (Field f : report.getClass().getDeclaredFields())
                if (Throwable.class.isAssignableFrom(f.getType())) { f.setAccessible(true); ((Throwable) f.get(report)).printStackTrace(); }
        } catch (Throwable t) { t.printStackTrace(); }
        System.err.flush(); System.exit(1);
    }

    /** A subclass of the game's class that fills in the abstract methods, whatever their names are. */
    static Class<?> complete(Class<?> game) throws Exception {
        if (!Modifier.isAbstract(game.getModifiers())) return game;
        String parent = game.getName().replace('.', '/'), name = parent + "OnSdos";
        ClassWriter w = new ClassWriter(ClassWriter.COMPUTE_MAXS);
        w.visit(V1_5, ACC_PUBLIC, name, null, parent, null);
        for (Constructor<?> c : game.getDeclaredConstructors()) {
            String d = describe(c.getParameterTypes()) + "V"; MethodVisitor m = w.visitMethod(ACC_PUBLIC, "<init>", d, null, null);
            m.visitCode(); m.visitVarInsn(ALOAD, 0); int at = 1;
            for (Class<?> p : c.getParameterTypes()) {
                m.visitVarInsn(p == long.class ? LLOAD : p == double.class ? DLOAD : p == float.class ? FLOAD : p.isPrimitive() ? ILOAD : ALOAD, at);
                at += p == long.class || p == double.class ? 2 : 1;
            }
            m.visitMethodInsn(INVOKESPECIAL, parent, "<init>", d, false); m.visitInsn(RETURN); m.visitMaxs(0, 0); m.visitEnd();
        }
        Set<String> done = new HashSet<>();
        for (Class<?> k = game; k != null; k = k.getSuperclass()) for (Method a : k.getDeclaredMethods()) {
            String d = describe(a.getParameterTypes()) + a.getReturnType().descriptorString();
            if (!done.add(a.getName() + d) || !Modifier.isAbstract(a.getModifiers())) continue;
            if (a.getReturnType() != void.class) throw new IllegalStateException("unknown abstract method " + a);
            MethodVisitor m = w.visitMethod(ACC_PUBLIC, a.getName(), d, null, null); m.visitCode();
            if (a.getParameterCount() == 1 && !a.getParameterTypes()[0].isPrimitive()) {
                m.visitVarInsn(ALOAD, 1); m.visitMethodInsn(INVOKESTATIC, "McStart", "crashed", "(Ljava/lang/Object;)V", false);
            }
            m.visitInsn(RETURN); m.visitMaxs(0, 0); m.visitEnd();
        }
        w.visitEnd();
        return MethodHandles.privateLookupIn(game, MethodHandles.lookup()).defineClass(w.toByteArray());
    }

    static String describe(Class<?>[] types) {
        StringBuilder s = new StringBuilder("("); for (Class<?> t : types) s.append(t.descriptorString()); return s.append(")").toString();
    }

    public static void main(String[] a) throws Throwable {
        String[] size = a[2].split("x"); int w = Integer.parseInt(size[0]), h = Integer.parseInt(size[1]);
        // The game keeps its files in .minecraft of the home folder; "linux" is the system it finds that for.
        sdos.McRun.settings(); System.setProperty("user.home", a[3]); System.setProperty("os.name", "Linux");
        Class<?> found = null;
        for (String n : new String[]{"net.minecraft.client.Minecraft", "com.mojang.minecraft.Minecraft", "net.minecraft.client.MinecraftApplet", "com.mojang.minecraft.MinecraftApplet"}) {
            Class<?> k; try { k = Class.forName(n, false, McStart.class.getClassLoader()); } catch (ClassNotFoundException e) { continue; }
            if (Runnable.class.isAssignableFrom(k)) { found = k; break; }
            // Some versions renamed the class: the applet has a field for it.
            for (Field f : k.getDeclaredFields()) if (Runnable.class.isAssignableFrom(f.getType()) && !f.getType().getName().startsWith("java")) found = f.getType();
            if (found != null) break;
        }
        if (found == null) throw new ClassNotFoundException("this version has no class Minecraft");
        Class<?> game = complete(found); Canvas screen = new Screen(w, h);
        Constructor<?> best = null;
        for (Constructor<?> c : game.getDeclaredConstructors()) if (best == null || c.getParameterCount() > best.getParameterCount()) best = c;
        Class<?>[] types = best.getParameterTypes(); Object[] values = new Object[types.length]; int numbers = 0;
        for (int i = 0; i < types.length; i++)
            values[i] = types[i] == int.class ? (Object) (numbers++ == 0 ? w : h) : types[i] == boolean.class ? (Object) false : types[i].isAssignableFrom(Screen.class) ? screen : null;
        best.setAccessible(true); Object minecraft = best.newInstance(values);

        // The player: the field whose class is made from two strings and holds only strings (the entry of a
        // server is made from two strings too, but it also has numbers). Its name differs in every version.
        for (Class<?> k = found; k != null && k != Object.class; k = k.getSuperclass()) for (Field f : k.getDeclaredFields()) {
            if (Modifier.isStatic(f.getModifiers()) || Modifier.isFinal(f.getModifiers()) || f.getType().isPrimitive() || f.getType().getName().startsWith("java")) continue;
            Constructor<?> c; try { c = f.getType().getDeclaredConstructor(String.class, String.class); } catch (NoSuchMethodException | NoClassDefFoundError e) { continue; }
            boolean strings = true;
            for (Field g : f.getType().getDeclaredFields()) if (!Modifier.isStatic(g.getModifiers()) && g.getType() != String.class) strings = false;
            if (!strings) continue;
            f.setAccessible(true); c.setAccessible(true);
            if (f.get(minecraft) == null && !Throwable.class.isAssignableFrom(f.getType())) { f.set(minecraft, c.newInstance(a[0], a[1])); System.out.println("McStart: player " + a[0]); }
        }
        Thread t = new Thread((Runnable) minecraft, "Minecraft main thread"); t.setPriority(Thread.MAX_PRIORITY); t.start();
        closing(found, minecraft);
    }

    /**
     * A game with a canvas believes it is an applet and never looks at the close button. Its main
     * loop runs while a volatile field is true; cleared, the game saves the world and ends itself.
     */
    static void closing(Class<?> found, Object minecraft) throws Exception {
        java.util.List<Field> running = new ArrayList<>();
        for (Class<?> k = found; k != null && k != Object.class; k = k.getSuperclass()) for (Field f : k.getDeclaredFields())
            if (f.getType() == boolean.class && Modifier.isVolatile(f.getModifiers()) && !Modifier.isStatic(f.getModifiers())) { f.setAccessible(true); running.add(f); }
        Class<?> display = Class.forName("org.lwjgl.opengl.Display");
        Method created = display.getMethod("isCreated"), close = display.getMethod("isCloseRequested");
        Thread w = new Thread(() -> {
            try {
                while (true) {
                    Thread.sleep(200);
                    if (!(Boolean) created.invoke(null) || !(Boolean) close.invoke(null)) continue;
                    System.out.println("McStart: closing");
                    if (running.isEmpty()) System.exit(0);
                    for (Field f : running) f.setBoolean(minecraft, false);
                }
            } catch (InterruptedException | ReflectiveOperationException e) { e.printStackTrace(); }
        }, "Close button");
        w.setDaemon(true); w.start();
    }
}
