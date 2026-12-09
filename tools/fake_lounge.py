#!/usr/bin/env python3
"""A stand-in for YouTube's Lounge API and a phone casting to the app, for
testing "Link with TV code" without a phone.

Run the app with MANATEE_LOUNGE_URL=http://127.0.0.1:PORT and its pairing
and bind requests come here instead of www.youtube.com:

    GET  /api/lounge/pairing/generate_screen_id        a screen id
    POST /api/lounge/pairing/get_lounge_token_batch    a token for it
    POST /api/lounge/pairing/get_pairing_code          a 12-digit code
    POST /api/lounge/bc/bind (count=0)                 a new session: "c",
                                                       "S", loungeStatus
    GET  /api/lounge/bc/bind?RID=rpc                   the long poll: the
                                                       phone's messages,
                                                       a noop now and then,
                                                       closed after --poll-s
    POST /api/lounge/bc/bind (count>0)                 the screen's messages,
                                                       printed as SCREEN lines

The phone is driven over HTTP (the app's cast-remote script command does
this):

    POST /fake/remote {"name": "...", "args": {...}}

    connect      the phone joins (remoteConnected, as the YouTube app does)
    disconnect   the phone leaves (remoteDisconnected)
    drop         forget the session: the next bind request gets 400
                 "Unknown SID", as YouTube answers an expired session
    anything     sent to the screen as it is (setPlaylist, play, pause,
                 seekTo, setVolume, next, previous, stopVideo, getNowPlaying)

The shapes follow what YouTube sends (chunks of "length\\n[[index,[name,
payload]]]", string values in payloads, devices as a JSON string).
"""
import argparse
import json
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PHONE = {'app': 'ios-phone-youtube', 'pairingType': 'cast', 'capabilities': 'que,dsdtr,atp',
         'clientName': 'ios', 'experiments': '', 'name': 'Test iPhone', 'id': 'phone-1',
         'type': 'REMOTE_CONTROL', 'device': '{"app":"ios-phone-youtube","clientName":"ios"}'}


class Lounge:
    def __init__(self):
        self.cv = threading.Condition()
        self.sid = None
        self.messages = []    # [index, [name, payload]] for this session
        self.phone = False
        self.sessions = 0
        self.token = 'FAKE-LOUNGE-TOKEN'

    def push(self, name, payload=None):
        with self.cv:
            entry = [len(self.messages), [name] + ([payload] if payload is not None else [])]
            self.messages.append(entry)
            self.cv.notify_all()

    def devices(self):
        d = [{'app': 'manatee', 'type': 'LOUNGE_SCREEN', 'name': 'Manatee', 'id': 'screen'}]
        if self.phone:
            d.append(PHONE)
        return json.dumps(d)


def chunk(entries):
    js = json.dumps(entries, separators=(',', ':'))
    return ('%d\n%s\n' % (len(js) + 1, js)).encode()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', type=int, default=8099)
    ap.add_argument('--bind', default='127.0.0.1')
    ap.add_argument('--poll-s', type=float, default=25, help='seconds before the server ends a long poll')
    ap.add_argument('--noop-s', type=float, default=10, help='seconds between noops')
    args = ap.parse_args()
    L = Lounge()

    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.0'

        def log_message(self, fmt, *a):
            sys.stderr.write('fake_lounge: ' + (fmt % a) + '\n')

        def send(self, code, body, ctype='text/plain'):
            if isinstance(body, (dict, list)):
                body = json.dumps(body)
                ctype = 'application/json'
            if isinstance(body, str):
                body = body.encode()
            self.send_response(code)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def query(self):
            return {k: v[0] for k, v in urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query,
                                                               keep_blank_values=True).items()}

        def form(self):
            n = int(self.headers.get('Content-Length') or 0)
            raw = self.rfile.read(n).decode() if n else ''
            return raw, {k: v[0] for k, v in urllib.parse.parse_qs(raw, keep_blank_values=True).items()}

        def do_GET(self):
            path = urllib.parse.urlparse(self.path).path
            q = self.query()
            if path == '/api/lounge/pairing/generate_screen_id':
                self.send(200, 'fakescreen0123456789')
            elif path == '/api/lounge/bc/bind' and q.get('RID') == 'rpc':
                self.poll(q)
            else:
                self.send(404, 'not found')

        def poll(self, q):
            with L.cv:
                if q.get('SID') != L.sid or not L.sid:
                    self.send(400, 'Unknown SID')
                    return
                sid = L.sid
            aid = int(q.get('AID') or 0)
            self.send_response(200)
            self.send_header('Content-Type', 'application/json; charset=utf-8')
            self.end_headers()
            end = time.time() + args.poll_s
            next_noop = time.time() + args.noop_s
            sent = aid
            try:
                while time.time() < end:
                    with L.cv:
                        if L.sid != sid:
                            return
                        todo = [m for m in L.messages if m[0] > sent]
                        if not todo:
                            L.cv.wait(timeout=0.5)
                            todo = [m for m in L.messages if m[0] > sent]
                    if todo:
                        self.wfile.write(chunk(todo))
                        self.wfile.flush()
                        sent = todo[-1][0]
                    elif time.time() >= next_noop:
                        L.push('noop')
                        next_noop = time.time() + args.noop_s
            except (BrokenPipeError, ConnectionResetError):
                pass

        def do_POST(self):
            path = urllib.parse.urlparse(self.path).path
            q = self.query()
            if path == '/fake/remote':
                n = int(self.headers.get('Content-Length') or 0)
                body = json.loads(self.rfile.read(n) or b'{}')
                name, a = body.get('name', ''), body.get('args', {})
                print('PHONE %s %s' % (name, json.dumps(a, sort_keys=True)), flush=True)
                if name == 'connect':
                    L.phone = True
                    L.push('remoteConnected', {k: PHONE[k] for k in ('app', 'pairingType', 'capabilities',
                                                                     'clientName', 'name', 'id', 'device')})
                elif name == 'disconnect':
                    L.phone = False
                    L.push('remoteDisconnected', {'app': PHONE['app'], 'name': PHONE['name'], 'id': PHONE['id']})
                elif name == 'drop':
                    with L.cv:
                        L.sid = None
                        L.cv.notify_all()
                else:
                    L.push(name, {k: str(v) for k, v in a.items()})
                self.send(200, 'ok')
                return
            raw, f = self.form()
            if path == '/api/lounge/pairing/get_lounge_token_batch':
                print('TOKEN screen=%s' % f.get('screen_ids', ''), flush=True)
                now = int(time.time() * 1000)
                self.send(200, {'screens': [{'screenId': f.get('screen_ids', ''), 'loungeToken': L.token,
                                             'expiration': now + 14 * 86400000,
                                             'refreshIntervalInMillis': 13 * 86400000,
                                             'loungeTokenLifespanMs': 14 * 86400000}]})
            elif path == '/api/lounge/pairing/get_pairing_code':
                print('PAIRING app=%s name=%s screen=%s token_ok=%d' % (
                    f.get('app'), f.get('screen_name'), f.get('screen_id'),
                    int(f.get('lounge_token') == L.token)), flush=True)
                self.send(200, '123456789012')
            elif path == '/api/lounge/bc/bind' and 'SID' not in q:
                ok = (q.get('device') == 'LOUNGE_SCREEN' and q.get('loungeIdToken') == L.token and
                      f.get('count') == '0')
                print('BIND name=%s app=%s ok=%d' % (q.get('name'), q.get('app'), int(ok)), flush=True)
                if not ok:
                    self.send(401, 'Unauthorized')
                    return
                with L.cv:
                    L.sessions += 1
                    L.sid = 'SID%d' % L.sessions
                    L.messages = []
                    L.cv.notify_all()
                L.push('c', None)
                L.messages[-1][1] = ['c', L.sid, '', 8]
                L.push('S', 'GS%d' % L.sessions)
                L.messages[-1][1] = ['S', 'GS%d' % L.sessions]
                L.push('loungeStatus', {'devices': L.devices(), 'connectionEventDetails': ''})
                body = chunk(L.messages)
                self.send(200, body, 'application/json')
            elif path == '/api/lounge/bc/bind':
                if q.get('SID') != L.sid or not L.sid:
                    self.send(400, 'Unknown SID')
                    return
                count = int(f.get('count') or 0)
                for i in range(count):
                    p = 'req%d_' % i
                    name = f.get(p + '_sc', '')
                    fields = ' '.join('%s=%s' % (k[len(p):], v) for k, v in sorted(f.items())
                                      if k.startswith(p) and k != p + '_sc')
                    print('SCREEN %s %s' % (name, fields), flush=True)
                self.send(200, 'ok')
            else:
                self.send(404, 'not found')

    srv = ThreadingHTTPServer((args.bind, args.port), Handler)
    srv.daemon_threads = True
    print('fake_lounge on http://%s:%d' % (args.bind, args.port), flush=True)
    srv.serve_forever()


if __name__ == '__main__':
    main()
