package org.lwjgl.opengl;

import java.awt.Canvas;
import java.nio.ByteBuffer;
import java.nio.FloatBuffer;
import java.nio.IntBuffer;
import org.lwjgl.LWJGLException;
import org.lwjgl.input.Keyboard;
import org.lwjgl.input.Mouse;

/** Display, Keyboard and Mouse on SDOS (sdos.c). All calls come from the thread that made the window. */
final class SdosDisplay implements DisplayImplementation {
	private static final int KEY_DOWN = 1, BUTTONS = 3;
	/** USB key number to LWJGL key number. */
	private static final int[] KEYS = new int[256];
	static {
		int[] letters = { Keyboard.KEY_A, Keyboard.KEY_B, Keyboard.KEY_C, Keyboard.KEY_D, Keyboard.KEY_E, Keyboard.KEY_F, Keyboard.KEY_G, Keyboard.KEY_H, Keyboard.KEY_I, Keyboard.KEY_J,
			Keyboard.KEY_K, Keyboard.KEY_L, Keyboard.KEY_M, Keyboard.KEY_N, Keyboard.KEY_O, Keyboard.KEY_P, Keyboard.KEY_Q, Keyboard.KEY_R, Keyboard.KEY_S, Keyboard.KEY_T, Keyboard.KEY_U,
			Keyboard.KEY_V, Keyboard.KEY_W, Keyboard.KEY_X, Keyboard.KEY_Y, Keyboard.KEY_Z, Keyboard.KEY_1, Keyboard.KEY_2, Keyboard.KEY_3, Keyboard.KEY_4, Keyboard.KEY_5, Keyboard.KEY_6,
			Keyboard.KEY_7, Keyboard.KEY_8, Keyboard.KEY_9, Keyboard.KEY_0, Keyboard.KEY_RETURN, Keyboard.KEY_ESCAPE, Keyboard.KEY_BACK, Keyboard.KEY_TAB, Keyboard.KEY_SPACE, Keyboard.KEY_MINUS,
			Keyboard.KEY_EQUALS, Keyboard.KEY_LBRACKET, Keyboard.KEY_RBRACKET, Keyboard.KEY_BACKSLASH, Keyboard.KEY_BACKSLASH, Keyboard.KEY_SEMICOLON, Keyboard.KEY_APOSTROPHE, Keyboard.KEY_GRAVE,
			Keyboard.KEY_COMMA, Keyboard.KEY_PERIOD, Keyboard.KEY_SLASH, Keyboard.KEY_CAPITAL, Keyboard.KEY_F1, Keyboard.KEY_F2, Keyboard.KEY_F3, Keyboard.KEY_F4, Keyboard.KEY_F5, Keyboard.KEY_F6,
			Keyboard.KEY_F7, Keyboard.KEY_F8, Keyboard.KEY_F9, Keyboard.KEY_F10, Keyboard.KEY_F11, Keyboard.KEY_F12, Keyboard.KEY_SYSRQ, Keyboard.KEY_SCROLL, Keyboard.KEY_PAUSE, Keyboard.KEY_INSERT,
			Keyboard.KEY_HOME, Keyboard.KEY_PRIOR, Keyboard.KEY_DELETE, Keyboard.KEY_END, Keyboard.KEY_NEXT, Keyboard.KEY_RIGHT, Keyboard.KEY_LEFT, Keyboard.KEY_DOWN, Keyboard.KEY_UP,
			Keyboard.KEY_NUMLOCK, Keyboard.KEY_DIVIDE, Keyboard.KEY_MULTIPLY, Keyboard.KEY_SUBTRACT, Keyboard.KEY_ADD, Keyboard.KEY_NUMPADENTER, Keyboard.KEY_NUMPAD1, Keyboard.KEY_NUMPAD2,
			Keyboard.KEY_NUMPAD3, Keyboard.KEY_NUMPAD4, Keyboard.KEY_NUMPAD5, Keyboard.KEY_NUMPAD6, Keyboard.KEY_NUMPAD7, Keyboard.KEY_NUMPAD8, Keyboard.KEY_NUMPAD9, Keyboard.KEY_NUMPAD0, Keyboard.KEY_DECIMAL };
		System.arraycopy(letters, 0, KEYS, 4, letters.length);
		int[] held = { Keyboard.KEY_LCONTROL, Keyboard.KEY_LSHIFT, Keyboard.KEY_LMENU, Keyboard.KEY_LMETA, Keyboard.KEY_RCONTROL, Keyboard.KEY_RSHIFT, Keyboard.KEY_RMENU, Keyboard.KEY_RMETA };
		System.arraycopy(held, 0, KEYS, 224, held.length);
	}

	static native boolean nOpen(int width, int height, String title);
	static native void nClose();
	static native void nSwap();
	static native boolean nSurface(int width, int height);
	static native void nTitle(String title);
	static native boolean nCloseRequested();
	/** The size for the whole screen (a large screen: half of it, each pixel is shown as four), then its real size. */
	static native void nScreen(int[] size);
	static native void nMouse(int[] state);
	static native void nGrab(boolean grab);
	static native boolean nKey(int[] event);

	private String title = "";
	private DisplayMode mode;
	private boolean open, grabbed, closing;
	private final byte[] down = new byte[Keyboard.KEYBOARD_SIZE];
	private final int[] mouse = new int[6], key = new int[4];
	private int buttons, x, y, dx, dy;
	private EventQueue keys, clicks;
	private final ByteBuffer key_event = ByteBuffer.allocate(Keyboard.EVENT_SIZE), mouse_event = ByteBuffer.allocate(Mouse.EVENT_SIZE);

	public void createWindow(DrawableLWJGL drawable, DisplayMode mode, Canvas parent, int x, int y) throws LWJGLException {
		// SDOS has no AWT windows. A canvas of the program only gives the size (mode): the game gets a window of its own.
		if ( !nOpen(mode.getWidth(), mode.getHeight(), title) ) throw new LWJGLException("The SDOS desktop gave no window");
		if ( !nSurface(mode.getWidth(), mode.getHeight()) ) { nClose(); throw new LWJGLException("Not enough memory for a picture of this size"); }
		this.mode = mode; open = true; closing = false;
	}
	public void destroyWindow() { if ( open ) { open = grabbed = false; nClose(); } }
	public void switchDisplayMode(DisplayMode mode) { }
	public void resetDisplayMode() { }
	public int getGammaRampLength() { return 0; }
	public void setGammaRamp(FloatBuffer ramp) throws LWJGLException { throw new LWJGLException("No gamma ramp"); }
	public String getAdapter() { return "SDOS"; }
	public String getVersion() { return "1.0"; }
	public DisplayMode init() { int[] s = new int[4]; nScreen(s); return new DisplayMode(s[0], s[1], 32, 60); }
	public DisplayMode[] getAvailableDisplayModes() {
		DisplayMode screen = init(); int[] real = new int[4]; nScreen(real); int[][] sizes = { { real[2], real[3] }, { 320, 240 }, { 427, 240 }, { 640, 360 }, { 640, 480 }, { 854, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 } };
		java.util.ArrayList<DisplayMode> all = new java.util.ArrayList<DisplayMode>(); all.add(screen);
		for ( int[] s : sizes ) if ( s[0] <= real[2] && s[1] <= real[3] && !(s[0] == screen.getWidth() && s[1] == screen.getHeight()) ) all.add(new DisplayMode(s[0], s[1], 32, 60));
		return all.toArray(new DisplayMode[all.size()]);
	}
	public void setTitle(String title) { this.title = title; if ( open ) nTitle(title); }
	public boolean isCloseRequested() { closing |= open && nCloseRequested(); boolean result = closing; closing = false; return result; }
	public boolean isVisible() { return open; }
	public boolean isActive() { return open; }
	public boolean isDirty() { return false; }
	public PeerInfo createPeerInfo(PixelFormat format, ContextAttribs attribs) { return new SdosContext.Peer(); }
	/** Reads the devices, also for programs that never look at the mouse: the frame of the window needs it. */
	public void update() { if ( open ) { readDevices(); } }
	public void reshape(int x, int y, int width, int height) { }
	public int getPbufferCapabilities() { return 0; }
	public boolean isBufferLost(PeerInfo handle) { return false; }
	public PeerInfo createPbuffer(int width, int height, PixelFormat format, ContextAttribs attribs, IntBuffer format_caps, IntBuffer buffer_attribs) throws LWJGLException { throw new LWJGLException("No pbuffers"); }
	public void setPbufferAttrib(PeerInfo handle, int attrib, int value) { throw new UnsupportedOperationException(); }
	public void bindTexImageToPbuffer(PeerInfo handle, int buffer) { throw new UnsupportedOperationException(); }
	public void releaseTexImageFromPbuffer(PeerInfo handle, int buffer) { throw new UnsupportedOperationException(); }
	public int setIcon(ByteBuffer[] icons) { return 0; }
	public void setResizable(boolean resizable) { }
	public boolean wasResized() { return false; }
	public int getWidth() { return mode == null ? 0 : mode.getWidth(); }
	public int getHeight() { return mode == null ? 0 : mode.getHeight(); }
	public int getX() { return 0; }
	public int getY() { return 0; }
	public float getPixelScaleFactor() { return 1f; }

	private void readDevices() {
		while ( nKey(key) ) {
			int code = key[1] >= 0 && key[1] < KEYS.length ? KEYS[key[1]] : 0; boolean pressed = key[0] == KEY_DOWN;
			if ( code == 0 && key[2] == 0 ) continue;
			down[code] = (byte)(pressed ? 1 : 0);
			if ( keys == null ) continue;
			key_event.clear(); key_event.putInt(code).put((byte)(pressed ? 1 : 0)).putInt(pressed ? key[2] : 0).putLong(System.nanoTime()).put((byte)(key[3] != 0 ? 1 : 0)).flip();
			keys.putEvent(key_event);
		}
		nMouse(mouse);
		int mx = mouse[2], my = mouse[3], pressed = mouse[4];
		x = mouse[0]; y = mouse[1]; dx += mx; dy += my;
		if ( clicks != null ) {
			if ( mx != 0 || my != 0 ) clickEvent(-1, false, mx, my);
			for ( int b = 0; b < BUTTONS; b++ ) if ( ((pressed ^ buttons) >> b & 1) != 0 ) clickEvent(b, (pressed >> b & 1) != 0, 0, 0);
		}
		buttons = pressed;
	}
	private void clickEvent(int button, boolean pressed, int mx, int my) {
		mouse_event.clear(); mouse_event.put((byte)button).put((byte)(pressed ? 1 : 0)).putInt(grabbed ? mx : x).putInt(grabbed ? my : y).putInt(0).putLong(System.nanoTime()).flip();
		clicks.putEvent(mouse_event);
	}

	public boolean hasWheel() { return false; }
	public int getButtonCount() { return BUTTONS; }
	public void createMouse() { clicks = new EventQueue(Mouse.EVENT_SIZE); }
	public void destroyMouse() { grabMouse(false); clicks = null; }
	public void pollMouse(IntBuffer coords, ByteBuffer state) {
		if ( open ) readDevices();
		coords.put(0, grabbed ? dx : x).put(1, grabbed ? dy : y).put(2, 0); dx = dy = 0;
		for ( int b = 0; b < BUTTONS && b < state.capacity(); b++ ) state.put(b, (byte)(buttons >> b & 1));
	}
	public void readMouse(ByteBuffer buffer) { if ( clicks != null ) clicks.copyEvents(buffer); }
	public void grabMouse(boolean grab) { if ( grab != grabbed && open ) { grabbed = grab; nGrab(grab); dx = dy = 0; if ( clicks != null ) clicks.clearEvents(); } }
	public int getNativeCursorCapabilities() { return 0; }
	public void setCursorPosition(int x, int y) { }
	public void setNativeCursor(Object handle) { }
	public int getMinCursorSize() { return 0; }
	public int getMaxCursorSize() { return 0; }
	public void createKeyboard() { keys = new EventQueue(Keyboard.EVENT_SIZE); }
	public void destroyKeyboard() { keys = null; }
	public void pollKeyboard(ByteBuffer state) { if ( open ) readDevices(); int old = state.position(); state.put(down); state.position(old); }
	public void readKeyboard(ByteBuffer buffer) { if ( keys != null ) keys.copyEvents(buffer); }
	public Object createCursor(int width, int height, int x, int y, int count, IntBuffer images, IntBuffer delays) throws LWJGLException { throw new LWJGLException("No cursors of its own"); }
	public void destroyCursor(Object cursor) { }
	public boolean isInsideWindow() { return mouse[5] != 0; }
}
