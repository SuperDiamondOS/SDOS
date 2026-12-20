"""Advertise math/runtime functions supplied when H264.LIB is finally linked.

FFmpeg's configure link probes cannot see our freestanding runtime archive.
Leaving these false creates fallback static functions conflicting with newlib.
"""
from pathlib import Path
import re
import sys

path = Path(sys.argv[1])
text = path.read_text()
for name in 'CBRT CBRTF COPYSIGN ERF HYPOT RINT LRINT LRINTF ROUND ROUNDF TRUNC TRUNCF GETENV'.split():
    text = re.sub(r'(#define HAVE_' + name + r') [01]\b', r'\1 1', text)
text = text.replace('#define getenv(x) NULL\n', '')
if path.read_text() != text:
    path.write_text(text)
