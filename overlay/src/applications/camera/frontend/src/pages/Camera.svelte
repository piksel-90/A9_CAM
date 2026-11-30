<script>
import {onMount} from 'svelte';
let playing=true,src='/stream',quality=2,adaptive=true,lowLatency=true,rotate180=false,stats={},status='',busy=false,timer,retry,disposed=false;
const num=n=>Number(n||0);
let sd={},sdMessage='',sdBusy=false,lastSent=-1,lastChange=Date.now(),polling=false;
let health={},rawTemp='–',diagMessage='';
let power={},powerMessage='',powerBusy=false,sleepSeconds=600;
const powerNames=['Gotowa','Standby','Standby czasowy','Shutdown (USB nadal zasilane)'];
const sdStates=['Nieaktywna','Test odczytu','FAT32 gotowa','Uruchamianie','Nagrywanie','Zatrzymano','Błąd'];
async function timedGet(url){const c=new AbortController();const id=setTimeout(()=>c.abort(),4500);try{return await fetch(url,{cache:'no-store',signal:c.signal});}finally{clearTimeout(id);}}
async function readSD(){try{const r=await timedGet('/sd-status.json');if(r.ok)sd=await r.json();}catch(e){sdMessage=e.message;}}
async function sdAction(action){
    if(action==='start'&&!confirm('Eksperymentalny zapis. Użyj pustej karty testowej FAT32. Kontynuować?'))return;
    sdBusy=true;
    if(action!=='stop'){stop();await new Promise(r=>setTimeout(r,1200));}
    try{const r=await fetch('/sd-'+action,{method:'POST'});sdMessage=await r.text();if(!r.ok)sdMessage='HTTP '+r.status+': '+sdMessage;await readSD();}
    catch(e){sdMessage=e.message;}finally{sdBusy=false;}
}
async function readHealth(){try{const r=await timedGet('/health.json');if(r.ok)health=await r.json();}catch(e){diagMessage=e.message;}}
async function diagAction(action){
    try{const r=await fetch('/'+action,{method:'POST'});if(!r.ok)throw Error(await r.text());
        if(action==='temp-sample'){const j=await r.json();rawTemp=j.raw;diagMessage='Surowy ADC, bez kalibracji °C';}
        else diagMessage=await r.text();
        await readHealth();
    }catch(e){diagMessage=e.message;}
}
async function readPower(){
    try{const r=await timedGet('/power.json');if(r.ok){power=await r.json();if(power.mode)stop();}}
    catch(e){powerMessage=e.message;}
}
async function powerAction(action){
    if(action==='shutdown'&&!confirm('Zatrzymać obraz i zakończyć zapis SD przed odłączeniem zasilania?'))return;
    if(action==='sleep'&&(!Number.isInteger(sleepSeconds)||sleepSeconds<1||sleepSeconds>86400)){powerMessage='Podaj 1–86400 sekund';return;}
    powerBusy=true;
    if(action!=='wake')stop();
    try{
        const r=await fetch('/'+action,{method:'POST',...(action==='sleep'?{body:String(sleepSeconds)}:{})});
        powerMessage=await r.text();if(!r.ok)powerMessage='HTTP '+r.status+': '+powerMessage;
        await readPower();
    }catch(e){powerMessage=e.message;}finally{powerBusy=false;}
}
async function poll(){
    if(polling||disposed)return;polling=true;
    try{await readPower();await readStats();await readSD();await readHealth();
        if(stats.sent!==lastSent){lastSent=stats.sent;lastChange=Date.now();}
        if(playing&&!busy&&!sdBusy&&![1,3,4].includes(sd.state)&&Date.now()-lastChange>15000){
            lastChange=Date.now();start();
        }
    }finally{polling=false;}
}
async function readStats(initial=false){try{const r=await timedGet('/camera-stats.json');if(!r.ok)throw Error('HTTP '+r.status);stats=await r.json();if(initial){quality=stats.quality;adaptive=!!stats.adaptive;lowLatency=!!stats.low_latency;rotate180=!!stats.rotate180;}}catch(e){status='Statystyki: '+e.message;}}
function start(){if(power.mode||powerBusy)return;clearTimeout(retry);playing=true;lastChange=Date.now();src='/stream?t='+Date.now();}
function stop(){clearTimeout(retry);playing=false;}
function failed(){if(power.mode||powerBusy||[1,3,4].includes(sd.state)){stop();return;}if(playing&&!busy&&!disposed){clearTimeout(retry);retry=setTimeout(start,1500);}}
async function apply(){busy=true;stop();try{const r=await fetch('/camera-tune',{method:'POST',body:[quality,+adaptive,+lowLatency,+rotate180].join(' ')});if(!r.ok)throw Error('HTTP '+r.status);status='Zastosowano do kolejnego strumienia (RAM).';await new Promise(r=>setTimeout(r,700));}catch(e){status='Błąd: '+e.message;}finally{busy=false;if(!disposed)start();}}
onMount(()=>{readPower();readStats(true);readSD();readHealth();timer=setInterval(poll,2000);return()=>{disposed=true;clearInterval(timer);clearTimeout(retry);};});
</script>
<div class="camera">
<h2>PotatoCam · OV7691 · TEST 7 120MHz</h2>
{#if playing}<img src={src} alt="Strumień kamery" width="640" height="480" on:error={failed}/>{/if}
<div><button on:click={start} disabled={busy||playing||power.mode||powerBusy||[1,3,4].includes(sd.state)}>Podgląd</button> <button on:click={stop} disabled={busy||!playing}>Zatrzymaj (VLC)</button></div>
<fieldset><legend>Ustawienia obrazu i transmisji</legend>
<label>Docelowy JPEG <select bind:value={quality}><option value={0}>8–16 KiB (szybkość)</option><option value={1}>12–24 KiB (balans)</option><option value={2}>16–30 KiB (jakość)</option></select></label>
<label><input type="checkbox" bind:checked={adaptive}/> Adaptacyjna kompresja</label>
<label><input type="checkbox" bind:checked={lowLatency}/> TCP_NODELAY</label>
<label><input type="checkbox" bind:checked={rotate180}/> Obrót obrazu o 180° (montaż do góry nogami)</label>
<button on:click={apply} disabled={busy||power.mode||powerBusy}>Zastosuj i wznów</button>
<small>VGA 640×480. Ustawienia RAM; restart przywraca domyślne (obrót 0°). Jeden odbiorca obrazu.</small><p>{status}</p>
</fieldset>
<fieldset><legend>Statystyki sesji</legend>
<p>{stats.active?'Aktywna':'Nieaktywna / ostatnia sesja'} · FPS {stats.ms?(num(stats.sent)*1000/stats.ms).toFixed(2):'–'} · kb/s {stats.ms?(num(stats.bytes)*8/stats.ms).toFixed(0):'–'}</p>
<p>Wysłane {num(stats.sent)} · Bufor {num(stats.buf)} · DMA {num(stats.dma)} · JPEG {num(stats.jpg)} · Starsze {num(stats.stale)}</p>
<p>Restarty {num(stats.resets)} · Wysyłanie {stats.sent?(num(stats.send_ms)/stats.sent).toFixed(1):'–'} ms/kl. · Cel JPEG {num(stats.target)/1024} KiB · TCP_NODELAY {stats.nodelay?'OK':'nieaktywny'}</p>
<small>URL VLC: {typeof location!=='undefined'?location.origin+'/stream':'/stream'}</small>
</fieldset>
<fieldset><legend>microSD — eksperymentalne nagrywanie</legend>
<p>{sdStates[sd.state]||'Brak danych'} · {sd.sectors?(sd.sectors*512/1e9).toFixed(2)+' GB':'–'} · pliki {num(sd.files)} · klatki {num(sd.frames)}</p>
<p>{sd.file||'–'} · FATFS {num(sd.fs_error)} · HOST {num(sd.host_error)} · CMD {num(sd.cmd)} · IRQ 0x{num(sd.irq).toString(16)} · Kamera {num(sd.camera_error)}</p>
<button on:click={()=>sdAction('probe')} disabled={sdBusy||power.mode||powerBusy||[1,3,4].includes(sd.state)}>Test karty (tylko odczyt)</button>
<button on:click={()=>sdAction('start')} disabled={sdBusy||power.mode||powerBusy||!sd.verified||[1,3,4].includes(sd.state)}>Nagraj AVI</button>
<button on:click={()=>sdAction('stop')} disabled={sdBusy||![3,4].includes(sd.state)}>Zatrzymaj zapis</button>
<p>{sdMessage}</p>
<small>Pusta karta SDHC FAT32 (8–32 GB). Brak formatowania i nadpisywania. Pliki około 30 s, do 5 kl./s, bez dźwięku. Podgląd i VLC muszą być zatrzymane. Przed wyjęciem karty zakończ zapis i poczekaj na stan Zatrzymano.</small>
</fieldset>
<fieldset><legend>Diagnostyka UART / temperatura</legend>
<p>CPU {num(health.cpu_hz)/1e6} MHz · RAM {num(health.heap)} B · UART błędy {num(health.uart_fail)} · utracone bajty {num(health.uart_drop)} · restarty {num(health.uart_resets)}</p>
<p>DPLL unlock {num(health.dpll_unlocks)} · IRQ {health.dpll_irq_enabled?'włączone':'wyłączone'} · ADC temperatury {rawTemp}</p>
<p>Boot etap {num(health.boot_stage)} · main heartbeat {num(health.main_age_ms)/1000} s temu · WDT stale {num(health.watchdog_stale)}</p>
<p>Boot RAW: charge 0x{num(health.boot_charge).toString(16)} · retention 0x{num(health.boot_retention).toString(16)} · clock 0x{num(health.boot_clock).toString(16)} · wdt 0x{num(health.boot_wdt).toString(16)}</p>
<a href="/log.txt" target="_blank" rel="noreferrer">Log RAM (ostatnie 2 KiB)</a>
<button on:click={()=>diagAction('uart-reset')}>Restart UART</button>
<button on:click={()=>diagAction('temp-sample')}>Odczytaj ADC temperatury</button>
<p>{diagMessage}</p><small>ADC eksperymentalny, bez przeliczenia na °C. Nie używaj obu konsol równocześnie.</small>
</fieldset>
<fieldset><legend>Zasilanie / tryb pracy</legend>
<p>{powerNames[power.mode]||'Brak danych'} {power.draining?' · kończenie sesji / zapisu SD':''} {power.mode===2?' · '+power.seconds_left+' s':''}</p>
<button on:click={()=>powerAction('standby')} disabled={powerBusy||power.draining}>Standby</button>
<button on:click={()=>powerAction('wake')} disabled={powerBusy||!power.mode||power.draining}>Wake</button>
<button on:click={()=>powerAction('shutdown')} disabled={powerBusy||power.draining}>Shutdown</button>
<label>Czas pauzy (s) <input type="number" min="1" max="86400" bind:value={sleepSeconds}/></label>
<button on:click={()=>powerAction('sleep')} disabled={powerBusy||power.draining}>Sleep</button>
<p>{powerMessage}</p>
<small>Wi-Fi, WWW i Telnet pozostają aktywne. Sleep odlicza po zakończeniu zapisu i pozwala ponownie uruchomić obraz; VLC i zapis SD wymagają ręcznego startu. Shutdown nie odcina USB. Poczekaj na koniec sesji i sprawdź wynik SD przed odłączeniem.</small>
</fieldset></div>
<style>.camera{display:flex;flex-direction:column;align-items:center;gap:.65rem;}img{max-width:100%;height:auto;}fieldset{width:min(95%,640px);box-sizing:border-box;}label,small{display:block;margin:.55rem 0;}button,select{padding:.4rem;}</style>