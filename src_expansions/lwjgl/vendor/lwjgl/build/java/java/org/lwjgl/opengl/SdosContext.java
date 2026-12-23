package org.lwjgl.opengl;

import java.nio.ByteBuffer;
import java.nio.IntBuffer;
import org.lwjgl.BufferUtils;
import org.lwjgl.LWJGLException;

/** The one software OpenGL context (gl.c). It may move between threads, but only one uses it at a time. */
final class SdosContext implements ContextImplementation {
	private static boolean exists;
	private static ByteBuffer current;

	/** The PeerInfo of the window: nothing to lock. */
	static final class Peer extends PeerInfo {
		Peer() { super(BufferUtils.createByteBuffer(8)); }
		protected void doLockAndInitHandle() { }
		protected void doUnlock() { }
	}

	public synchronized ByteBuffer create(PeerInfo peer, IntBuffer attribs, ByteBuffer shared) throws LWJGLException {
		if ( exists ) throw new LWJGLException("SDOS has one OpenGL context at a time");
		exists = true;
		return BufferUtils.createByteBuffer(8);
	}
	public void swapBuffers() { SdosDisplay.nSwap(); }
	public void releaseDrawable(ByteBuffer handle) { }
	public synchronized void releaseCurrentContext() { current = null; }
	public void update(ByteBuffer handle) { }
	public synchronized void makeCurrent(PeerInfo peer, ByteBuffer handle) { current = handle; }
	public synchronized boolean isCurrent(ByteBuffer handle) { return current == handle; }
	public void setSwapInterval(int value) { }
	public synchronized void destroy(PeerInfo peer, ByteBuffer handle) { if ( current == handle ) current = null; exists = false; }
}
