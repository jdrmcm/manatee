#!/usr/bin/env python3
"""A stand-in for YouTube's sign-in and TV client, for testing the
signed-in YouTube pages without a Google account.

Run the app with MATINEE_YOUTUBE_URL=http://127.0.0.1:PORT and every
InnerTube and OAuth request goes here instead of www.youtube.com:

    GET  /tv, /s/.../base.js     the TV page and the script with a client id
    POST /o/oauth2/device/code   a device code and a user code
    POST /o/oauth2/token         "authorization_pending" for a few polls,
                                 then tokens (or --deny, --expire); refreshes
    POST /o/oauth2/revoke        logged as REVOKE
    POST /youtubei/v1/account/accounts_list   tests/innertube/tv_accounts.json
    POST /youtubei/v1/browse     the TV fixtures by browse id (home,
                                 subscriptions, Watch Later and other
                                 playlists, the playlist library, history)
    anything else                an empty InnerTube answer

Pictures in the fixtures point at i.ytimg.com and yt3 hosts, which the app
fetches as usual.

    --polls N        polls answered "pending" before the verdict (default 2)
    --deny           deny the code instead of approving it
    --expire         let the code expire instead
    --revoked        answer refreshes with invalid_grant (a revoked grant)
    --expires-in S   access token lifetime (default 3600)
"""
import argparse
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
FIXTURES = os.path.join(HERE, '..', 'tests', 'innertube')


def fixture(name):
    with open(os.path.join(FIXTURES, name), 'rb') as f:
        return f.read()


class State:
    polls = 0
    refreshes = 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', type=int, default=8098)
    ap.add_argument('--bind', default='127.0.0.1')
    ap.add_argument('--polls', type=int, default=2)
    ap.add_argument('--deny', action='store_true')
    ap.add_argument('--expire', action='store_true')
    ap.add_argument('--revoked', action='store_true')
    ap.add_argument('--expires-in', type=int, default=3600)
    args = ap.parse_args()

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *a):
            sys.stderr.write('fake_youtube: ' + (fmt % a) + '\n')

        def send(self, code, body, ctype='application/json'):
            if isinstance(body, (dict, list)):
                body = json.dumps(body).encode()
            elif isinstance(body, str):
                body = body.encode()
            self.send_response(code)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path.startswith('/tv'):
                self.send(200, '<html><script id="base-js" src="/s/_/kabuki/base.js" nonce="n"></script></html>',
                          'text/html')
            elif self.path.startswith('/s/_/kabuki/base.js'):
                self.send(200, 'var c={clientId:"000-fake.apps.googleusercontent.com",Xq:"FAKESECRET"};',
                          'text/javascript')
            else:
                self.send(404, {'error': 'not found'})

        def do_POST(self):
            n = int(self.headers.get('Content-Length') or 0)
            raw = self.rfile.read(n) if n else b''
            try:
                body = json.loads(raw) if raw else {}
            except ValueError:
                body = {}
            path = self.path.split('?')[0]
            if path == '/o/oauth2/device/code':
                State.polls = 0
                self.send(200, {'device_code': 'FAKE-DEVICE', 'user_code': 'FAK-ECO-DEX', 'expires_in': 1800,
                                'interval': 2, 'verification_url': 'https://yt.be/activate'})
            elif path == '/o/oauth2/token':
                if body.get('grant_type') == 'refresh_token':
                    if args.revoked:
                        self.send(400, {'error': 'invalid_grant'})
                        return
                    State.refreshes += 1
                    self.send(200, {'access_token': 'FAKE-AT%d' % (State.refreshes + 1),
                                    'expires_in': args.expires_in})
                    return
                State.polls += 1
                if State.polls <= args.polls:
                    self.send(428, {'error': 'authorization_pending'})
                elif args.deny:
                    self.send(403, {'error': 'access_denied'})
                elif args.expire:
                    self.send(400, {'error': 'expired_token'})
                else:
                    print('APPROVED', flush=True)
                    self.send(200, {'access_token': 'FAKE-AT1', 'refresh_token': 'FAKE-RT',
                                    'expires_in': args.expires_in, 'token_type': 'Bearer'})
            elif path == '/o/oauth2/revoke':
                print('REVOKE', flush=True)
                self.send(200, {})
            elif path == '/youtubei/v1/account/accounts_list':
                self.send(200, fixture('tv_accounts.json'))
            elif path == '/youtubei/v1/browse' and self.headers.get('Authorization', '').startswith('Bearer '):
                if 'continuation' in body:
                    self.send(200, fixture('tv_playlist_more.json'))
                    return
                b = body.get('browseId', '')
                name = {'default': 'tv_home.json', 'FEwhat_to_watch': 'tv_home.json',
                        'FEsubscriptions': 'tv_subscriptions.json', 'FEplaylist_aggregation': 'tv_playlists.json',
                        'FEhistory': 'tv_history_old.json'}.get(b)
                if not name and b.startswith('VL'):
                    name = 'tv_playlist.json'
                if name:
                    self.send(200, fixture(name))
                else:
                    self.send(404, {'error': {'code': 404}})
            else:
                self.send(200, {'responseContext': {}})

    srv = ThreadingHTTPServer((args.bind, args.port), Handler)
    print('fake_youtube on http://%s:%d' % (args.bind, args.port), flush=True)
    srv.serve_forever()


if __name__ == '__main__':
    main()
