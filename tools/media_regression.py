"""Windows x64. Exercise missing media and transient callback stalls against a local SDK.
Arguments: decksdk.dll, dual-video test deck, PPTX with two filename-only media parts.
Use --stress for the original 79 ms delays or --readback-spike for 112 ms.
The latter exercises a scheduling miss exceeding three frame intervals.
Both require the same local dual-video fixture and keep all 300 frames.
"""
import ctypes as c
from pathlib import Path
import sys
import tempfile
import time
import zipfile
import json

U, H, T = c.c_uint32, c.c_void_p, c.c_int64
video = c.CFUNCTYPE(None, H, H, U, U, U, T)
audio = c.CFUNCTYPE(None, H, H, U, T)
event = c.CFUNCTYPE(None, H, U, c.c_int, H)
log = c.CFUNCTYPE(None, H, U, c.c_int, c.c_char_p)


class Object(c.Structure):
    _fields_ = [('generation', c.c_uint64), ('id', U), ('video', U),
                ('phase', U), ('gain', c.c_float), ('position', T), ('duration', T)]


class Config(c.Structure):
    _fields_ = [('values', U*5), ('user', H), ('video', video), ('audio', audio), ('event', event)]


def check(rc):
    if rc:
        raise RuntimeError(rc)


def run(dll, path, mode, delay_ms=79):
    sdk = c.CDLL(str(dll.resolve()))
    player = H()
    frames, pcm, failed, errors, traces, done, ended = [], [], [], [], [], [], []
    stalled = set()
    started = False

    @video
    def output(_, buf, w, h, stride, t):
        if not started:
            return
        frames.append(t)
        if mode == 'stress' and 0 < t < 9500000 and t % 1000000 == 0 and t not in stalled:
            stalled.add(t)
            # One transient missed deadline. The callback contract still
            # requires normal clients to return immediately.
            time.sleep(delay_ms / 1000)

    @audio
    def sound(_, buf, n, t):
        pcm.append((t, n))

    @event
    def events(_, kind, rc, state):
        nonlocal started
        if kind == 3:
            started = True
        if kind == 6:
            done.append(kind)
            started = False
        if kind == 8:
            errors.append(rc)

    @event
    def objects(_, kind, rc, ptr):
        obj = c.cast(ptr, c.POINTER(Object)).contents
        if kind == 6:
            items = (Object*8)()
            count = U()
            status = sdk.ds_media_list(player, items, 8, c.byref(count))
            present = any(t.id == obj.id and t.phase == 6 for t in items[:count.value])
            failed.append((obj.id, rc, status == 0 and present))
        if kind == 5:
            ended.append(obj.id)

    @log
    def logs(_, kind, rc, msg):
        if rc:
            traces.append(msg.decode())

    cfg = Config((c.sizeof(Config), 1, 1920, 1080, 30), None, output, sound, events)
    check(sdk.ds_create(c.byref(cfg), c.byref(player)))
    try:
        if mode != 'stress':
            check(sdk.ds_media_listen(player, objects))
        check(sdk.ds_set_log_callback(player, logs))
        check(sdk.ds_set_realtime(player, int(mode == 'stress')))
        check(sdk.ds_open(player, str(path.resolve()).encode()))

        def wait():
            state = (U*10)()
            deadline = time.monotonic() + 22
            while time.monotonic() < deadline:
                check(sdk.ds_get_state(player, state))
                if state[4] in (1, 5):
                    return state
                time.sleep(.005)
            raise TimeoutError(mode)

        if mode == 'stub':
            wait()
            for page in [1, 2, 1]:
                check(sdk.ds_goto(player, page))
                state = wait()
                assert state[0] == page and state[4] == 1
        else:
            check(sdk.ds_goto(player, 5))
            then = time.monotonic()
            check(sdk.ds_next(player))
            state = wait()
            elapsed = time.monotonic() - then
            assert state[4] == 1
    finally:
        check(sdk.ds_destroy(player))
    result = dict(mode=mode, frames=len(frames), pcm=sum(n for t,n in pcm),
                  failed=failed, errors=errors, ended=ended, finished=len(done),
                  traces=traces, injected=len(stalled))
    if mode != 'stub':
        result['elapsed'] = round(elapsed, 4)
    if mode == 'stress':
        result['delay_ms'] = delay_ms
    print(json.dumps(result), flush=True)
    assert not errors
    if mode != 'stress':
        assert failed and all(rc == -4 and present for _,rc,present in failed)
        assert len(traces) == len(failed) and all('filename only' in s for s in traces)
        if mode == 'stub':
            assert len(failed) >= 3
        else:
            assert len(failed) == len(ended) == 1
    if mode != 'stub':
        assert len(frames) == 300 and all(abs(t-i*1000000/30)<1 for i,t in enumerate(frames))
        assert result['pcm'] == 480375 and len(done) == 1
        assert all(abs(t+n*1e6/48000-u)<=2 for (t,n),(u,_) in zip(pcm,pcm[1:]))
        if mode == 'stress':
            assert len(stalled) == 9 and elapsed < 13


if __name__ == '__main__':
    dll, dual = map(Path, sys.argv[1:3])
    if sys.argv[3] in ('--stress', '--readback-spike'):
        run(dll, dual, 'stress', 112 if sys.argv[3]=='--readback-spike' else 79)
    else:
        run(dll, Path(sys.argv[3]), 'stub')
        with tempfile.TemporaryDirectory() as work:
            dst = Path(work)/'mixed.pptx'
            with zipfile.ZipFile(dual) as source, zipfile.ZipFile(dst, 'w') as result:
                for n in source.namelist():
                    data = b'clip.mp4\n' if n.startswith('ppt/media/media2.') else source.read(n)
                    result.writestr(n, data)
            run(dll, dst, 'mixed')
