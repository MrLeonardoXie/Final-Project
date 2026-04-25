#!/usr/bin/env python3

import os
import posixpath
import sys
from errno import EADDRINUSE
from http import HTTPStatus
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlsplit


class RangeRequestHandler(SimpleHTTPRequestHandler):
    def translate_path(self, path):
        path = urlsplit(path).path
        path = posixpath.normpath(unquote(path))
        words = [word for word in path.split("/") if word]
        result = Path.cwd()
        for word in words:
            if word in (os.curdir, os.pardir):
                continue
            result /= word
        return str(result)

    def send_head(self):
        path = self.translate_path(self.path)
        if os.path.isdir(path):
            for index in ("index.html", "index.htm"):
                index_path = os.path.join(path, index)
                if os.path.exists(index_path):
                    path = index_path
                    break
            else:
                return self.list_directory(path)

        content_type = self.guess_type(path)
        try:
            file_handle = open(path, "rb")
        except OSError:
            self.send_error(HTTPStatus.NOT_FOUND, "File not found")
            return None

        file_size = os.fstat(file_handle.fileno()).st_size
        range_header = self.headers.get("Range")
        if not range_header:
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-type", content_type)
            self.send_header("Content-Length", str(file_size))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            return file_handle

        try:
            units, value = range_header.strip().split("=", 1)
            if units != "bytes":
                raise ValueError
            start_text, end_text = value.split("-", 1)
            if start_text:
                start = int(start_text)
                end = int(end_text) if end_text else file_size - 1
            else:
                suffix_length = int(end_text)
                start = max(0, file_size - suffix_length)
                end = file_size - 1
            start = max(0, start)
            end = min(file_size - 1, end)
            if start > end:
                raise ValueError
        except ValueError:
            file_handle.close()
            self.send_error(HTTPStatus.REQUESTED_RANGE_NOT_SATISFIABLE)
            return None

        self.range = (start, end)
        file_handle.seek(start)
        self.send_response(HTTPStatus.PARTIAL_CONTENT)
        self.send_header("Content-type", content_type)
        self.send_header("Content-Range", f"bytes {start}-{end}/{file_size}")
        self.send_header("Content-Length", str(end - start + 1))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()
        return file_handle

    def copyfile(self, source, outputfile):
        if hasattr(self, "range"):
            start, end = self.range
            remaining = end - start + 1
            try:
                while remaining > 0:
                    chunk = source.read(min(64 * 1024, remaining))
                    if not chunk:
                        break
                    outputfile.write(chunk)
                    remaining -= len(chunk)
            except (BrokenPipeError, ConnectionResetError):
                # Browsers often cancel in-flight range requests when seeking.
                # Treat that as a normal disconnect instead of logging a traceback.
                pass
            finally:
                del self.range
            return
        super().copyfile(source, outputfile)


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
    try:
        server = ThreadingHTTPServer(("", port), RangeRequestHandler)
    except OSError as exc:
        if exc.errno != EADDRINUSE:
            raise
        print(
            f"Port {port} is already in use. "
            f"Stop the existing server or try: python3 serve_player.py {port + 1}",
            file=sys.stderr,
        )
        raise SystemExit(1) from exc
    print(f"Serving with Range support at http://localhost:{port}/player/")
    server.serve_forever()


if __name__ == "__main__":
    main()
