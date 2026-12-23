import java.nio.ByteBuffer;
import java.nio.FloatBuffer;
import java.nio.ShortBuffer;
import org.lwjgl.BufferUtils;
import org.lwjgl.Sys;
import org.lwjgl.input.Keyboard;
import org.lwjgl.input.Mouse;
import org.lwjgl.openal.AL;
import org.lwjgl.openal.AL10;
import org.lwjgl.opengl.Display;
import org.lwjgl.opengl.DisplayMode;
import org.lwjgl.opengl.GL11;
import org.lwjgl.util.glu.GLU;

/** A turning cube with LWJGL. Drag with the mouse to turn it, Space plays a tone, Esc ends.
    "Cube 30" draws 30 pictures, checks what OpenGL and OpenAL did, and ends. */
public class Cube {
    static final int W = 320, H = 240;
    static int bad;

    static void check(String what, boolean ok) { System.out.println((ok ? "ok   " : "FAIL ") + what); if (!ok) bad++; }

    static int texture() {
        ByteBuffer px = BufferUtils.createByteBuffer(64 * 64 * 4);
        for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) {
            boolean light = (x / 8 + y / 8) % 2 == 0;
            px.put((byte) (light ? 255 : 40)).put((byte) (light ? 200 : 90)).put((byte) (light ? 60 : 200)).put((byte) 255);
        }
        px.flip();
        int id = GL11.glGenTextures();
        GL11.glBindTexture(GL11.GL_TEXTURE_2D, id);
        GL11.glTexParameteri(GL11.GL_TEXTURE_2D, GL11.GL_TEXTURE_MIN_FILTER, GL11.GL_NEAREST);
        GL11.glTexParameteri(GL11.GL_TEXTURE_2D, GL11.GL_TEXTURE_MAG_FILTER, GL11.GL_NEAREST);
        GL11.glTexImage2D(GL11.GL_TEXTURE_2D, 0, GL11.GL_RGBA, 64, 64, 0, GL11.GL_RGBA, GL11.GL_UNSIGNED_BYTE, px);
        return id;
    }

    static void side(float nx, float ny, float nz, float[][] c) {
        GL11.glNormal3f(nx, ny, nz);
        for (int i = 0; i < 4; i++) {
            GL11.glTexCoord2f(i == 1 || i == 2 ? 1 : 0, i >= 2 ? 1 : 0);
            GL11.glVertex3f(c[i][0], c[i][1], c[i][2]);
        }
    }

    static void cube() {
        GL11.glBegin(GL11.GL_QUADS);
        side(0, 0, 1, new float[][] {{-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}});
        side(0, 0, -1, new float[][] {{1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}});
        side(1, 0, 0, new float[][] {{1, -1, 1}, {1, -1, -1}, {1, 1, -1}, {1, 1, 1}});
        side(-1, 0, 0, new float[][] {{-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1}});
        side(0, 1, 0, new float[][] {{-1, 1, 1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1}});
        side(0, -1, 0, new float[][] {{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}});
        GL11.glEnd();
    }

    /** A second of a 440 Hz tone that fades out, or 0 without sound. */
    static int tone() {
        try { AL.create(); } catch (Exception e) { System.out.println("No sound: " + e.getMessage()); return 0; }
        ShortBuffer pcm = BufferUtils.createShortBuffer(22050);
        for (int i = 0; i < 22050; i++) pcm.put((short) (Math.sin(i * 440 * 2 * Math.PI / 22050) * 9000 * (22050 - i) / 22050));
        pcm.flip();
        int buffer = AL10.alGenBuffers(), source = AL10.alGenSources();
        AL10.alBufferData(buffer, AL10.AL_FORMAT_MONO16, pcm, 22050);
        AL10.alSourcei(source, AL10.AL_BUFFER, buffer);
        return AL10.alGetError() == AL10.AL_NO_ERROR ? source : 0;
    }

    static FloatBuffer four(float a, float b, float c, float d) {
        FloatBuffer f = BufferUtils.createFloatBuffer(4); f.put(a).put(b).put(c).put(d).flip(); return f;
    }

    public static void main(String[] args) throws Exception {
        int pictures = args.length > 0 ? Integer.parseInt(args[0]) : 0;
        System.out.println("LWJGL " + Sys.getVersion() + " on " + System.getProperty("os.name"));
        Display.setDisplayMode(new DisplayMode(W, H)); Display.setTitle("Cube"); Display.create();
        System.out.println("OpenGL " + GL11.glGetString(GL11.GL_VERSION) + ", " + GL11.glGetString(GL11.GL_RENDERER));
        texture();
        GL11.glEnable(GL11.GL_TEXTURE_2D); GL11.glEnable(GL11.GL_DEPTH_TEST); GL11.glEnable(GL11.GL_CULL_FACE);
        GL11.glEnable(GL11.GL_LIGHTING); GL11.glEnable(GL11.GL_LIGHT0);
        GL11.glLight(GL11.GL_LIGHT0, GL11.GL_POSITION, four(1, 2, 4, 0));
        GL11.glClearColor(0.1f, 0.1f, 0.2f, 1);
        GL11.glMatrixMode(GL11.GL_PROJECTION); GLU.gluPerspective(45, (float) W / H, 1, 100); GL11.glMatrixMode(GL11.GL_MODELVIEW);
        int source = tone(), count = 0; float turn = 30, tilt = 20; long start = System.nanoTime();
        if (source != 0) AL10.alSourcePlay(source);
        boolean playing = source != 0 && AL10.alGetSourcei(source, AL10.AL_SOURCE_STATE) == AL10.AL_PLAYING;
        while (!Display.isCloseRequested() && (pictures == 0 || count < pictures)) {
            while (Keyboard.next()) if (Keyboard.getEventKeyState()) {
                if (Keyboard.getEventKey() == Keyboard.KEY_ESCAPE) pictures = count + 1;
                if (Keyboard.getEventKey() == Keyboard.KEY_SPACE && source != 0) AL10.alSourcePlay(source);
            }
            int dx = Mouse.getDX(), dy = Mouse.getDY();
            if (Mouse.isButtonDown(0)) { turn += dx; tilt -= dy; } else turn += 2;
            GL11.glClear(GL11.GL_COLOR_BUFFER_BIT | GL11.GL_DEPTH_BUFFER_BIT); GL11.glLoadIdentity();
            GL11.glTranslatef(0, 0, -5); GL11.glRotatef(tilt, 1, 0, 0); GL11.glRotatef(turn, 0, 1, 0);
            cube(); Display.update(); count++;
        }
        double seconds = (System.nanoTime() - start) / 1e9;
        System.out.printf("%d pictures in %.1f s, %.1f per second%n", count, seconds, count / seconds);
        if (args.length > 0) {
            ByteBuffer p = BufferUtils.createByteBuffer(W * H * 4);
            GL11.glReadPixels(0, 0, W, H, GL11.GL_RGBA, GL11.GL_UNSIGNED_BYTE, p);
            int middle = (H / 2 * W + W / 2) * 4;
            check("background in the corner", (p.get(0) & 255) < 40 && (p.get(2) & 255) > 40 && (p.get(2) & 255) < 70);
            check("cube in the middle", (p.get(middle) & 255) + (p.get(middle + 1) & 255) + (p.get(middle + 2) & 255) > 120);
            check("no OpenGL error", GL11.glGetError() == GL11.GL_NO_ERROR);
            check("keyboard and mouse", Keyboard.isCreated() && Mouse.isCreated());
            System.out.println(source == 0 ? "sound was not tested" : (playing ? "ok   " : "FAIL ") + "tone played"); if (source != 0 && !playing) bad++;
            System.out.println("Cube: " + bad + " failed");
        }
        if (AL.isCreated()) AL.destroy();
        Display.destroy(); System.exit(bad == 0 ? 0 : 1);
    }
}
