package org.lwjgl;

/** Sys on SDOS: no AWT and no Swing. */
final class SdosSys extends DefaultSysImplementation {
	public int getRequiredJNIVersion() { return 19; }
	public boolean has64Bit() { return true; }
	public long getTime() { return System.nanoTime() / 1000000L; }
	public void alert(String title, String message) { System.err.println(title + ": " + message); }
	public boolean openURL(String url) { return false; }
	public String getClipboard() { return null; }
}
