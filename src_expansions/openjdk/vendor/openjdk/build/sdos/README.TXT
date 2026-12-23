OpenJDK 21 for SDOS

  JAVAC /SDOS/EXAMPLES/JAVA/Hello.java -d .
  JAVA -cp . Hello

JAVA takes the usual options, JAVAC those of the Java compiler. Both start with
settings that suit SDOS (serial garbage collector, at most 256 MB for objects, 192 MB
for JAVAC). Options in the environment variable JAVA_OPTS come after them and win,
for example -Xmx512m.

There: java.base (collections, streams, files, threads, sockets, time ...) and the
compiler (java.compiler, jdk.compiler, jdk.zipfs).
Not there: AWT and Swing, java.net.http, java.sql, java.xml, java.logging, debugging
and monitoring (jdb, jcmd, JFR), and loading of native libraries.

This is the "Zero" VM: it interprets programs and makes no machine code, so heavy
calculations are many times slower than with Java on Linux or Windows.
