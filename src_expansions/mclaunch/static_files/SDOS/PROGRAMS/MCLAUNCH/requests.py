"""The small part of the "requests" package that minecraft-launcher-lib uses, on http.client.

Answers are read completely before get() returns, so a broken transfer is simply tried
again. Each thread keeps its connections open: the game has thousands of small files.
"""
import gzip as _gzip
import http.client as _http
import io as _io
import json as _json
import ssl as _ssl
import threading as _threading
import time as _time
import types as _types
from urllib.parse import urljoin as _urljoin, urlsplit as _urlsplit

received = 0        # bytes of all threads, for the progress display
TRIES = 4
_open = _threading.local()


class RequestException(OSError): pass
class HTTPError(RequestException): pass


ConnectionError = Timeout = RequestException


class _Raw(_io.BytesIO):
    decode_content = True


class Response:
    def __init__(self, url, status, reason, headers, content):
        self.url, self.status_code, self.reason, self.headers, self.content = url, status, reason, headers, content
        self.ok, self.raw, self.encoding = status < 400, _Raw(content), "utf-8"

    @property
    def text(self): return self.content.decode("utf-8", "replace")

    def json(self): return _json.loads(self.content)

    def raise_for_status(self):
        if not self.ok:
            raise HTTPError("%d %s: %s" % (self.status_code, self.reason, self.url))

    def close(self): pass
    def __enter__(self): return self
    def __exit__(self, *a): pass


def _connection(scheme, place):
    all_ = _open.__dict__.setdefault("all", {})
    c = all_.get((scheme, place))
    if c is None:
        c = all_[scheme, place] = (_http.HTTPSConnection if scheme == "https" else _http.HTTPConnection)(place, timeout=30)
    return c


def _once(method, url, body, headers):
    global received
    p = _urlsplit(url)
    if p.scheme not in ("http", "https"):
        raise RequestException("bad address: " + url)
    c = _connection(p.scheme, p.netloc)
    try:
        c.request(method, (p.path or "/") + ("?" + p.query if p.query else ""), body, headers)
        r = c.getresponse()
        parts = []
        while part := r.read(65536):
            parts.append(part)
            received += len(part)
        data = b"".join(parts)
        if r.length:
            raise _http.IncompleteRead(data, r.length)
    except BaseException:
        c.close()
        raise
    if r.will_close:
        c.close()
    if r.headers.get("Content-Encoding") == "gzip":
        data = _gzip.decompress(data)
    return Response(url, r.status, r.reason, r.headers, data)


def request(method, url, data=None, json=None, headers=None, stream=False, timeout=None, **_):
    h = {"Accept-Encoding": "gzip"}
    h.update(headers or {})
    if json is not None:
        data, h["Content-Type"] = _json.dumps(json).encode(), "application/json"
    for _ in range(6):
        for n in range(TRIES):
            try:
                r = _once(method, url, data, h)
                if r.status_code < 500:
                    break
            except _ssl.SSLCertVerificationError as e:
                raise RequestException(str(e)) from e
            except (OSError, _http.HTTPException) as e:
                if n == TRIES - 1:
                    raise RequestException("%s: %s" % (_urlsplit(url).netloc, e or type(e).__name__)) from e
            _time.sleep(n)
        if r.status_code not in (301, 302, 303, 307, 308) or "Location" not in r.headers:
            return r
        url = _urljoin(url, r.headers["Location"])
    raise RequestException("too many redirects: " + url)


def get(url, **k): return request("GET", url, **k)
def post(url, **k): return request("POST", url, **k)


class Session:
    headers = {}
    def get(self, url, **k): return get(url, **k)
    def post(self, url, **k): return post(url, **k)
    def close(self): pass
    def __enter__(self): return self
    def __exit__(self, *a): pass


session = Session
sessions = _types.SimpleNamespace(Session=Session)
models = _types.SimpleNamespace(Response=Response)
exceptions = _types.SimpleNamespace(RequestException=RequestException, HTTPError=HTTPError, ConnectionError=ConnectionError, Timeout=Timeout)
