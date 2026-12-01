# T8 evidence probe: OpenSSL (python urllib) requests to OpenCode Zen / Go.
# The API key is read from ~/.config/opencode/opencode.json at runtime and is never printed or stored.
import json, os, ssl, sys, time, random, string, urllib.request, urllib.error
cfg = json.load(open(os.path.expanduser('~/.config/opencode/opencode.json')))
key = cfg['provider']['opencode-go']['options']['apiKey']
print('ssl:', ssl.OPENSSL_VERSION)

def session_id():
    # same shape as opencode_zen_headers.h generate_opencode_session_id: ses_ + 12 hex + 14 base62
    ms = int(time.time() * 1000)
    hexs = format(ms * 0x1000 + 1, '012x')[-12:]
    b62 = string.digits + string.ascii_uppercase + string.ascii_lowercase
    return 'ses_' + hexs + ''.join(random.choice(b62) for _ in range(14))

def headers(bearer, json_body):
    h = {'User-Agent': 'opencode/latest/2.0.29/cli', 'x-opencode-client': 'cli',
         'Authorization': 'Bearer ' + bearer, 'x-opencode-project': 'global',
         'x-opencode-session': session_id(), 'x-opencode-session-id': session_id(),
         'x-session-affinity': session_id(), 'Accept': 'application/json'}
    if json_body is not None:
        h['Content-Type'] = 'application/json'
    return h

def call(label, method, url, bearer, body=None):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method=method, headers=headers(bearer, body))
    t0 = time.time()
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            status, raw = r.status, r.read()
    except urllib.error.HTTPError as e:
        status, raw = e.code, e.read()
    except Exception as e:
        print(f'[{label}] EXC {type(e).__name__}: {e}'); return None
    text = raw.decode('utf-8', 'replace').replace(key, '[KEY]')
    print(f'[{label}] {method} {url} -> HTTP {status} in {time.time()-t0:.1f}s, {len(raw)} bytes')
    print('   snippet:', text[:300].replace('\n', ' '))
    return status, text

# 1. Go model list
r = call('go-models', 'GET', 'https://opencode.ai/zen/go/v1/models', key)
go_ids = []
if r and r[0] == 200:
    try:
        go_ids = [m['id'] for m in json.loads(r[1]).get('data', [])]
    except Exception as e:
        print('parse error', e)
print('go model ids:', go_ids)
# 2. Go chat completion, one tiny request with the engine's model id
model = 'deepseek-v4.1-flash' if 'deepseek-v4.1-flash' in go_ids else (go_ids[0] if go_ids else 'deepseek-v4.1-flash')
call('go-chat', 'POST', 'https://opencode.ai/inference/go/v1/chat/completions', key,
     {'model': model, 'messages': [{'role': 'user', 'content': 'hi'}], 'max_tokens': 5, 'stream': False})

# 3. Free Zen model (public key, as apply_opencode_zen_headers does when no key)
r = call('zen-models', 'GET', 'https://opencode.ai/zen/v1/models', 'public')
free_ids = []
if r and r[0] == 200:
    try:
        free_ids = [m['id'] for m in json.loads(r[1]).get('data', []) if 'free' in m['id']]
    except Exception as e:
        print('parse error', e)
print('zen free ids:', free_ids)
if free_ids:
    call('zen-free-chat', 'POST', 'https://opencode.ai/zen/v1/chat/completions', 'public',
         {'model': free_ids[0], 'messages': [{'role': 'user', 'content': 'hi'}], 'max_tokens': 5, 'stream': False})
else:
    print('no free model listed; zen free chat not sent')
