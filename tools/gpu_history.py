"""Match local DeckPreview soak CSVs to Windows display and power events.
Run on the recording PC with original file modification times. Example:
python tools/gpu_history.py build/run1 build/run2 --output build/history.json
Only rising maxima are observable. 'recorded' is the approximate timestamp of
the first sample showing that maximum, not the instant the GPU stopped.
"""
import argparse
import csv
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import subprocess

QUERY = r"""
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
$queries=@(
    @{LogName='System';ProviderName='Microsoft-Windows-Kernel-Power';Id=566},
    @{LogName='Microsoft-Windows-Kernel-PnP/Device Management';Id=1010}
)
$events=@(foreach($filter in $queries){
    $filter.StartTime=[datetime]::Parse($env:D2F_FROM)
    $filter.EndTime=[datetime]::Parse($env:D2F_TO)
    $log=Get-WinEvent -ListLog $filter.LogName
    if(!$log.IsEnabled){throw "Disabled log: $($filter.LogName)"}
    try{$items=Get-WinEvent -FilterHashtable $filter}
    catch{if($_.FullyQualifiedErrorId -like 'NoMatchingEventsFound*'){continue};throw}
    foreach($item in $items){
        $x=@{}
        ([xml]$item.ToXml()).Event.EventData.Data | ForEach-Object {$x[$_.Name]=$_.'#text'}
        $t=$item.TimeCreated.ToString('yyyy-MM-ddTHH:mm:ss.fff')
        if($item.Id -eq 566){
            [pscustomobject]@{time=$t;id=566;reason=[int]$x.Reason;from=[int]$x.PreviousSessionType;to=[int]$x.NextSessionType}
        }elseif($x.DeviceInstanceId -like 'DISPLAY\*'){
            [pscustomobject]@{time=$t;id=1010;display=$x.DeviceInstanceId.Split('\')[1]}
        }
    }
})
ConvertTo-Json -InputObject $events -Compress
"""


def get_events(start, stop):
    env=dict(os.environ,D2F_FROM=start.isoformat(),D2F_TO=stop.isoformat())
    raw=subprocess.check_output(['powershell.exe','-NoProfile','-NonInteractive','-Command',QUERY],
                                env=env,encoding='utf-8-sig')
    return sorted(json.loads(raw),key=lambda e:e['time'])


def survey(file):
    with file.open(encoding='utf-8-sig') as src:
        data=list(csv.DictReader(src))
    if len(data)<2:raise ValueError('Empty log: '+str(file))
    elapsed=int(data[-1]['ms'])
    stop=datetime.fromtimestamp(file.stat().st_mtime)
    start=stop-timedelta(milliseconds=elapsed)
    events=get_events(start,stop)
    result=dict(run=file.parent.name,case=file.name,elapsed_ms=elapsed,
                start=start.isoformat(timespec='milliseconds'),status=data[-1]['status'],
                events=events,peaks=[])
    keys=['decode_us','compose_us','output_us','max_video_gap_ms','max_audio_gap_ms',
          'frame_lock_ms','watchdog_gap_ms','max_av_pts_us']
    for before,after in zip(data,data[1:]):
        if int(after['max_video_gap_ms'])<=max(250,int(before['max_video_gap_ms'])):
            continue
        t=start+timedelta(milliseconds=int(after['ms']))
        near=[dict(e,delta_ms=round((t-datetime.fromisoformat(e['time'])).total_seconds()*1000))
              for e in events if abs((t-datetime.fromisoformat(e['time'])).total_seconds())<=6]
        result['peaks'].append(dict(recorded=t.isoformat(timespec='milliseconds'),
            sample_width_ms=int(after['ms'])-int(before['ms']),events=near,
            previous={key:int(before[key]) for key in keys},current={key:int(after[key]) for key in keys}))
    for event in events:
        off=(datetime.fromisoformat(event['time'])-start).total_seconds()*1000
        preceding=max((i for i,r in enumerate(data) if int(r['ms'])<=off),default=0)
        following=next((i for i,r in enumerate(data) if int(r['ms'])>=off+6000),len(data)-1)
        event['skipped_delta_6s']=int(data[following]['skipped'])-int(data[preceding]['skipped'])
    return result


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('dirs',nargs='+',type=Path)
    p.add_argument('--output',type=Path,required=True)
    args=p.parse_args()
    runs=[]
    for folder in args.dirs:
        paths=sorted(folder.glob('*.pptx--*.csv'))
        if not paths:raise FileNotFoundError(folder)
        for path in paths:
            info=survey(path)
            runs.append(info)
            print(info['run'],info['case'],len(info['events']),'events',len(info['peaks']),'rising peaks')
    with args.output.open('x',encoding='utf8') as target:
        json.dump(runs,target,indent=2)
