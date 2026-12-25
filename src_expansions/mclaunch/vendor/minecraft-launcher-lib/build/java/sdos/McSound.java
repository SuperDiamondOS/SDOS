package sdos;

import java.lang.invoke.MethodHandles;
import java.io.InputStream;
import jdk.internal.org.objectweb.asm.ClassReader;
import jdk.internal.org.objectweb.asm.ClassVisitor;
import jdk.internal.org.objectweb.asm.ClassWriter;
import jdk.internal.org.objectweb.asm.MethodVisitor;
import static jdk.internal.org.objectweb.asm.Opcodes.*;

/**
 * Keeps the music of Minecraft before 1.14 alive. Its sound library plays all music in one thread.
 * When the game drops a song (a world opens) while that thread decodes it, the thread met a cleared
 * decoder, threw a NullPointerException and ended: no music until the game was started again.
 * The loop of that thread frees its lock and throws the exception on; here it calls survive() instead
 * and goes on with its loop, which then removes the dropped song itself.
 */
public class McSound {
    static final String THREAD = "paulscode.sound.StreamThread";
    private static int seen;

    /** Called in the place of "throw" in the loop of the music thread. */
    public static void survive(Throwable t) {
        if (t instanceof Error) throw (Error) t;
        if (seen++ < 5) System.err.println("McSound: a song was dropped while it was read (" + t.getClass().getSimpleName() + "), the music thread goes on");
        try { Thread.sleep(20); } catch (InterruptedException e) { /* the thread is woken for a new song: go on */ }
    }

    static byte[] patch(byte[] b) {
        int[] found = {0};
        ClassWriter w = new ClassWriter(0);
        new ClassReader(b).accept(new ClassVisitor(ASM8, w) {
            @Override public MethodVisitor visitMethod(int access, String name, String d, String s, String[] e) {
                MethodVisitor m = super.visitMethod(access, name, d, s, e);
                return !name.equals("run") || !d.equals("()V") ? m : new MethodVisitor(ASM8, m) {
                    @Override public void visitInsn(int op) {
                        if (op != ATHROW) { super.visitInsn(op); return; }
                        found[0]++; super.visitMethodInsn(INVOKESTATIC, "sdos/McSound", "survive", "(Ljava/lang/Throwable;)V", false);
                    }
                };
            }
        }, 0);
        return found[0] == 1 ? w.toByteArray() : null;
    }

    /** Before the game loads the class. Without the library (1.14 and later) this does nothing. */
    static void install() {
        ClassLoader l = McSound.class.getClassLoader();
        try (InputStream in = l.getResourceAsStream(THREAD.replace('.', '/') + ".class")) {
            if (in == null) return;
            byte[] b = patch(in.readAllBytes());
            if (b == null) { System.err.println("McSound: unknown music thread, left as it is"); return; }
            // A class of the same package lends its right to define classes there.
            MethodHandles.privateLookupIn(Class.forName("paulscode.sound.Vector3D", false, l), MethodHandles.lookup()).defineClass(b);
        } catch (Exception | LinkageError e) { System.err.println("McSound: the music thread is left as it is: " + e); }
    }
}