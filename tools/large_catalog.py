"""Fetch a paginated, compatible global directory without downloading audio."""
import catalog,json,datetime

def fetch():
    records=[];host='';complete=False
    import concurrent.futures,time
    progress=catalog.ROOT/'assets/.directory-progress.json'
    if progress.exists():
        checkpoint=json.loads(progress.read_text())
        if isinstance(checkpoint,dict) and checkpoint.get('version')==2:
            records=checkpoint['records']
    def page_at(offset):
        for attempt in range(3):
            try:return catalog.directory(dict(hidebroken='true',bitrateMax=192,limit=200,offset=offset,order='name'))
            except catalog.SourceError:
                if attempt==2:raise
                time.sleep(1+attempt)
    with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
        for start in range(len(records),60000,600):
            for page,host in pool.map(page_at,range(start,start+600,200)):
                records.extend(page)
                progress.write_text(json.dumps(dict(version=2,records=records),ensure_ascii=False))
                print(f'Directory records: {len(records)}',flush=True)
                if len(page)<200:complete=True;break
            if complete:break
    if complete:progress.unlink(missing_ok=True)
    stations=catalog.normalize(records)
    if not stations:raise catalog.SourceError('empty global directory')
    return dict(version=4,provider='Radio Browser',mirror=host,fetchedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),complete=complete,stations=stations)

if __name__=='__main__':
    data=fetch();path=catalog.ROOT/'assets/global-catalog.json'
    tmp=path.with_suffix('.tmp');tmp.write_text(json.dumps(data,ensure_ascii=False,separators=(',',':')));tmp.replace(path)
    print(f"Saved {len(data['stations'])} stations; {sum(s['hasGeo'] for s in data['stations'])} with coordinates")
