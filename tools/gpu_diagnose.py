"""Windows x64 diagnostic, run from an MSVC developer shell after build.ps1.
python tools/gpu_diagnose.py --ffmpeg D:/ff --deck mixed.pptx --repeat 3
The fixture has four mixed-rate videos on page 5. No power/display changes.
Raw GPU ETL files are transient. Only events for the two test PIDs are saved.
"""
from pathlib import Path
import argparse, csv, json, os, re, shutil, subprocess as sp, tempfile, time, uuid

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
MODES = {'baseline':'0','publish':'1','ffmpeg':'2','d3d':'3','consumer':'4','other_ffmpeg':'5','other_d3d':'6'}
DLLS = ['avformat-62','avcodec-62','avutil-60','swresample-6','swscale-9']


def patch(folder, file, old, new):
    path = folder / file
    text = path.read_text(encoding='utf-8')
    if text.count(old) != 1:
        raise RuntimeError(f'Unexpected hook count: {file} {old}')
    path.write_text(text.replace(old,new), encoding='utf-8')


def instrument(d,hold_ms):
    # Only change a scratch copy, including the simulated waits below.
    shutil.copy(TOOLS/'gpu_timing.hpp', d)
    patch(d,'deck.cpp','#include "decode.hpp"', '#include "gpu_timing.hpp"\n#include "decode.hpp"')
    for name,expr in [('send','avcodec_send_packet(codec,packet)'),('receive','avcodec_receive_frame(codec,f)')]:
        patch(d,'decode.hpp',expr, '[&]{timing::Span s{idx==v?"video_'+name+'":"audio_'+name+'"};return '+expr+';}()')
    patch(d,'gpu.hpp','if(hw)hw->lock(hw->lock_ctx);',
          'if(hw){timing::Span span{"ffmpeg_lock_wait"};hw->lock(hw->lock_ctx);}')
    patch(d,'gpu.hpp','if(!chosen)throw', 'if(chosen)fprintf(stderr,"adapter=%08lx%08lx\\n",luid.HighPart,luid.LowPart);\n        if(!chosen)throw')
    patch(d,'gpu.hpp','~Device(){',
          'std::thread holder;std::atomic<bool> holding{};\n'
          '    ~Device(){if(holder.joinable())holder.join();')
    patch(d,'gpu.hpp','auto c=g.ctx;', 'timing::Span render{"render"};auto c=g.ctx;')
    patch(d,'shared.inl','check(slot->key->ReleaseSync(1));',
          '{timing::Span s{"release_sync"};check(slot->key->ReleaseSync(1));}')
    patch(d,'shared.inl','auto lease=std::make_shared<Lease>();',
          'timing::Span acquire{"pool_acquire_locked"};auto lease=std::make_shared<Lease>();')
    patch(d,'accelerate.inl','        lease->publish();',r"""
        if(timing::inject()){
            char mode=timing::mode();
            if(mode=='1'){
                timing::Span s{"inject_publish"};Sleep(875);
            }else if(mode=='2'){
                gpu::Device::Lock hold(*graphics);
                timing::Span s{"inject_ffmpeg"};Sleep(875);
            }else if(mode=='3'){
                Microsoft::WRL::ComPtr<ID3D11Multithread> mt;
                gpu::check(graphics->d->QueryInterface(IID_PPV_ARGS(&mt)));
                mt->Enter();
                {timing::Span s{"inject_d3d"};Sleep(875);}
                mt->Leave();
            }else if(mode=='5'||mode=='6'){
                // Let a separate thread hold the lock, then perform the real
                // ReleaseSync without a sleep on the publication thread.
                auto* g=graphics.get();
                Microsoft::WRL::ComPtr<ID3D11Multithread> mt;
                gpu::check(g->d->QueryInterface(IID_PPV_ARGS(&mt)));
                g->holder=std::thread([g,mode,mt]{
                    auto delay=[&]{
                        timing::Span s{mode=='5'?"inject_other_ffmpeg":"inject_other_d3d"};
                        g->holding.store(true);g->holding.notify_all();
                        Sleep(875);
                    };
                    if(mode=='5'){gpu::Device::Lock hold(*g);delay();}
                    else{mt->Enter();delay();mt->Leave();}
                });
                g->holding.wait(false);
            }
        }
        lease->publish();""".replace("Sleep(875)",f"Sleep({hold_ms})"))
    patch(d,'accelerate.inl','if(background)serial.lock();',
          'if(background){timing::Span s{"publisher_gate_wait"};serial.lock();}')
    patch(d,'accelerate.inl','textureCb(cfg.user,&desc);',
          '{timing::Span s{v.shared?"@video":"static"};textureCb(cfg.user,&desc);}')
    patch(d,'multi.inl','auto frame=composite(due,planes,count,&pixels);',
          'auto frame=[&]{timing::Span s{"compose"};return composite(due,planes,count,&pixels);}();')
    patch(d,'multi.inl','std::lock_guard cb(isolatedTexture?textureGate:gate);l.lock();',
          'std::unique_lock cb(isolatedTexture?textureGate:gate,std::defer_lock);'
          '{timing::Span s{"compositor_gate_wait"};cb.lock();}'
          '{timing::Span s{"state_wait"};l.lock();}')


def build(d, ff, hold_ms):
    sdk = ROOT/'sdk'
    target = Path(os.environ.get('CARGO_TARGET_DIR',ROOT/'target')).resolve()
    for pat in ['*.hpp','*.inl','deck.cpp']:
        for file in (sdk/'src').glob(pat):
            shutil.copy(file,d)
    instrument(d,hold_ms)
    for dll in DLLS:
        shutil.copy(ff/'bin'/(dll+'.dll'),d)
    shutil.copytree(sdk/'bin/fonts',d/'fonts')
    shutil.copy(sdk/'bin/deck-font.exe',d)
    def cl(*args):
        sp.run(['cl.exe','/nologo','/MD','/O2','/EHsc','/std:c++20','/utf-8',
                '/I'+str(sdk/'include'),*args],cwd=d,check=True)
    cl(TOOLS/'gpu_observer.cpp','/Fe:observer.exe')
    cl(TOOLS/'texture_host.cpp',sdk/'lib/decksdk.lib','/Fe:host.exe')
    links=[a for dll in DLLS for a in ['/DELAYLOAD:'+dll+'.dll',target/(dll+'.lib')]]
    cl('/LD','/I'+str(ff/'include'),'deck.cpp','/Fe:decksdk.dll','/link',
       '/DEF:'+str(target/'legacy.def'),target/'release/deckcore.lib','delayimp.lib',*links,
       *'winmm.lib kernel32.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib advapi32.lib bcrypt.lib user32.lib ole32.lib gdi32.lib gdiplus.lib shell32.lib'.split())


def rows(p):
    with p.open(encoding='utf-8-sig') as f:
        return list(csv.DictReader(f))


def evaluate(run, pid, oid, mode, etw):
    data = rows(run/'host.csv')
    last=data[-1]
    if last['stage']!='idle' or any(int(last[k]) for k in ['errors','pcm_gaps','texture_errors']):
        raise RuntimeError(f'Incomplete host: {last}')
    observer = (run/'observer.log').read_text()
    trace = (run/'player.log').read_text()
    adapter = re.search('adapter=([0-9a-f]+)',observer)[1]
    if set(re.findall('adapter=([0-9a-f]+)',trace))!={adapter}:
        raise ValueError('D3D adapter mismatch')
    hz=int(re.search('hz=(\\d+)',observer)[1])
    spans=[]
    for line in trace.splitlines():
        if line.startswith('span,'):
            _,stage,tid,start,end=line.split(',')
            spans.append((stage,int(tid),int(start),int(end)))
    frames=sorted((a,b) for k,_,a,b in spans if k=='@video')
    window=[(k,a,b) for k,_,a,b in spans if k.startswith('inject_') or (mode=='consumer' and k=='@video' and b-a>hz*.75)]
    if len(window)!=int(mode!='baseline'):
        raise RuntimeError(f'Unexpected stall count: {window}')
    if window:
        kind,start,end=window[0]
    else:
        start=frames[min(74,len(frames)//2)][0]
        end=start+int(.875*hz)
    def ms(t):return round(t*1000/hz,3)
    def gaps(times):
        ts=sorted(t for t in times if start-hz*.25<=t<=end+hz*.5)
        return max([ms(t-s) for s,t in zip(ts,ts[1:])] or [None])
    def inside(x):return start<=x<end
    def peak(values):return max(values,default=None)
    ticks=[[int(r[k]) for k in ('begin','submitted','done')] for r in rows(run/'probe.csv')]
    work=[(a,b,c) for a,b,c in ticks if inside(c)]
    if not work or ticks[0][0]>start or ticks[-1][-1]<end:
        raise ValueError('Independent probe did not cover measurement')
    result=dict(mode=mode,player=pid,observer=oid,adapter=adapter,hz=hz,start=start,end=end,
        first_fresh_ms=next((ms(b-end) for a,b in frames if a>=end),None) if window else None,
        frames=int(last['frames']), pcm_signature=last['pcm_signature'],
        active_dxgi_mib=float(next(r['dxgi_mib'] for r in data if r['stage']=='active')),
        release_dxgi_mib=float(last['dxgi_mib']),
        interval_ms=ms(end-start),frame_gap_ms=round(int(last['max_gap_us'])/1000,3),
        entry_skew_ms=round(int(last['max_entry_us'])/1000,3),
        pcm_gap_ms=round(int(last['max_pcm_gap_us'])/1000,3),
        video_callbacks_during=sum(inside(b) for a,b in frames),
        probe_completed=len(work),probe_gap_ms=gaps(c for a,b,c in ticks),
        probe_submit_peak_ms=peak(ms(b-a) for a,b,c in work),
        probe_completion_peak_ms=peak(ms(c-a) for a,b,c in work),stages={})
    for name in sorted({s[0] for s in spans}):
        v=[(b-a,a,tid) for k,tid,a,b in spans if k==name and a<=end+hz*.25 and b>=start-hz*.05]
        if v:
            dt,a,tid=max(v)
            result['stages'][name]=dict(peak_ms=ms(dt),offset_ms=ms(a-start),thread_id=tid)
    if etw:
        events=rows(run/'events.csv')
        for who,num in [('player',pid),('probe',oid)]:
            times=[int(r['qpc']) for r in events if int(r['pid'])==num and r['event']=='178']
            if not any(frames[0][0]<=t<=frames[-1][1] for t in times):
                raise ValueError(f'No aligned DxgKrnl QueuePacket start events for {who}')
            result[who+'_queue_during']=sum(inside(t) for t in times)
            result[who+'_queue_gap_ms']=gaps(times)
    (run/'summary.json').write_text(json.dumps(result,indent=2))
    return result

def play(d,deck,mode,run,etw,play_ms):
    run.mkdir()
    session='D2FGpu'+uuid.uuid4().hex
    etl=run/'dxg.etl'
    if etw:
        sp.run(['logman','start',session,'-p','Microsoft-Windows-DxgKrnl','0x201','5',
                '-bs','256','-nb','128','256','-ct','perf','-o',etl,'-f','bincirc','-max','256','-ets'],check=True,stdout=sp.DEVNULL)
    try:
        with (run/'probe.csv').open('w') as out,(run/'observer.log').open('w') as err:
            probe=sp.Popen([d/'observer.exe',str(play_ms//1000+40)],cwd=run,stdout=out,stderr=err)
            try:
                time.sleep(.4)
                if probe.poll() is not None: raise RuntimeError('Observer startup failed')
                with (run/'host.csv').open('w') as f,(run/'player.log').open('w') as log:
                    player=sp.Popen([d/'host.exe',deck,'1','1',str(play_ms),'875' if mode=='consumer' else '0'],
                         cwd=run,stdout=f,stderr=log,env={**os.environ,'DOC2FRAME_DIAGNOSTIC':MODES[mode]})
                    try:
                        if player.wait(timeout=play_ms/1000+30): raise RuntimeError(f'Host failed: {run}')
                    finally:
                        if player.poll() is None:player.kill();player.wait()
            finally:
                (run/'observer.stop').touch()
                if probe.wait(timeout=8): raise RuntimeError('D3D observer failed')
    finally:
        if etw:
            sp.run(['logman','stop',session,'-ets'],check=True,stdout=sp.DEVNULL)
    if etw:
        with (run/'events.csv').open('w') as out,(run/'events.log').open('w') as err:
            sp.run([d/'observer.exe','--etl',etl,str(player.pid),str(probe.pid)],stdout=out,stderr=err,check=True)
        etl.unlink()
    return evaluate(run,player.pid,probe.pid,mode,etw)


def check_content(d, deck, hz):
    # Keep synchronous staging readback out of all timing cases. Compare the
    # first four seconds; the last host poll can vary by a callback.
    samples = {}
    for mode in ('baseline', 'other_d3d'):
        case = d / ('pixels-' + mode)
        case.mkdir()
        with (case/'host.csv').open('w') as f, (case/'player.log').open('w') as log:
            sp.run([d/'host.exe', deck, '1', '1', '4200', '0', 'pixels.csv'],
                   cwd=case, stdout=f, stderr=log, check=True, timeout=40,
                   env={**os.environ, 'DOC2FRAME_DIAGNOSTIC':MODES[mode]})
        data = rows(case/'host.csv')
        if data[-1]['stage'] != 'idle' or any(int(r['texture_errors']) for r in data):
            raise RuntimeError('Invalid content run')
        with (case/'pixels.csv').open() as f:
            frames = {int(t):(digest,int(us)) for t,digest,us in csv.reader(f) if int(t)<4000000}
        samples[mode] = frames, data[-1]['pcm_signature']
    (ref, pcm), (test, other_pcm) = samples.values()
    interval = [s.split(',')[3:] for s in (case/'player.log').read_text().splitlines()
                if s.startswith('span,inject_other_d3d,')]
    if len(interval)!=1:
        raise RuntimeError('Missing content injection')
    start,end = [int(t)*1000000//hz for t in interval[0]]
    # Frames missed while the device is unavailable are intentionally
    # skipped. Measure convergence on the same PTS after the decoder catches up.
    # Record time to resynchronization for ALL common PTS after the
    # injected wait. A newly delivered composite may contain a held layer.
    recovered = [t for t,(_,us) in test.items() if us>=end]
    common = sorted(ref.keys() & set(recovered))
    matches = sum(test[t][0]==ref[t][0] for t in common)
    differences = [t for t in common if test[t][0]!=ref[t][0]]
    late = [t for t in common if test[t][1]>=end+250000]
    stable = [t for t in common if test[t][1]>=end+1000000]
    stats = dict(reference=len(ref), test=len(test), after=len(recovered),
                 last_difference_ms=max(((test[t][1]-end)/1000 for t in differences),default=None),
                 common_250ms=len(late), mismatches_250ms=sum(t in differences for t in late),
                 common_1s=len(stable), mismatches_1s=sum(t in differences for t in stable),
                 common_after=len(common), matching_after=matches, pcm_equal=pcm==other_pcm)
    (d/'content.json').write_text(json.dumps(stats,indent=2))
    print(stats)
    if not (pcm==other_pcm and len(stable)>=10 and not stats['mismatches_1s']):
        raise RuntimeError('Check recovered frame PTS, sampled RGBA and PCM differences')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--deck',type=Path,required=True)
    parser.add_argument('--ffmpeg',type=Path,required=True)
    parser.add_argument('--repeat',type=int,choices=range(1,11),default=1)
    parser.add_argument('--modes',nargs='+',choices=MODES,default=list(MODES))
    parser.add_argument('--no-etw',action='store_true',help='For machines without ETW session permission')
    parser.add_argument('--play-ms',type=int,default=3200)
    parser.add_argument('--hold-ms',type=int,default=875,help='Artificial producer/device hold only. Consumer always uses 875 ms.')
    parser.add_argument('--check-content', action='store_true',
                        help='Run two additional four-second readback checks for mixed.pptx after recovery')
    args=parser.parse_args()
    if not 100<=args.hold_ms<=3000:parser.error('hold-ms must be 100 to 3000')
    if not 2600<=args.play_ms<=10000:parser.error('play-ms must be 2600 to 10000')
    deck=args.deck.resolve(strict=True)
    base=ROOT/'build'
    base.mkdir(exist_ok=True)
    output=Path(tempfile.mkdtemp(prefix='gpu-diagnose-',dir=base))
    print(output,flush=True)
    build(output,args.ffmpeg.resolve(strict=True),args.hold_ms)
    samples=[]
    for n in range(args.repeat):
        for mode in args.modes:
            case=output/f'{n+1}-{mode}'
            result=play(output,deck,mode,case,not args.no_etw,args.play_ms)
            result['requested_hold_ms']=args.hold_ms if mode not in ('consumer','baseline') else (875 if mode=='consumer' else 0)
            print(case.name,result['frame_gap_ms'],result['probe_gap_ms'],result.get('player_queue_during'),flush=True)
            samples.append(result)
            (output/'results.json').write_text(json.dumps(samples,indent=2))
    if args.check_content:
        check_content(output, deck, samples[0]['hz'])
