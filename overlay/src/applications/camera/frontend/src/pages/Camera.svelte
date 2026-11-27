<script>
import {onMount} from 'svelte';
let playing=true,src='/stream',quality=2,adaptive=true,lowLatency=true,mirror=false,stats={},status='',busy=false,timer,retry,disposed=false;
const num=n=>Number(n||0);
async function readStats(initial=false){try{const r=await fetch('/camera-stats.json',{cache:'no-store'});if(!r.ok)throw Error('HTTP '+r.status);stats=await r.json();if(initial){quality=stats.quality;adaptive=!!stats.adaptive;lowLatency=!!stats.low_latency;mirror=!!stats.mirror;}}catch(e){status='Statystyki: '+e.message;}}
function start(){clearTimeout(retry);playing=true;src='/stream?t='+Date.now();}
function stop(){clearTimeout(retry);playing=false;}
function failed(){if(playing&&!busy&&!disposed){clearTimeout(retry);retry=setTimeout(start,1500);}}
async function apply(){busy=true;stop();try{const r=await fetch('/camera-tune',{method:'POST',body:[quality,+adaptive,+lowLatency,+mirror].join(' ')});if(!r.ok)throw Error('HTTP '+r.status);status='Zastosowano do kolejnego strumienia (RAM).';await new Promise(r=>setTimeout(r,700));}catch(e){status='Błąd: '+e.message;}finally{busy=false;if(!disposed)start();}}
onMount(()=>{readStats(true);timer=setInterval(()=>readStats(),2000);return()=>{disposed=true;clearInterval(timer);clearTimeout(retry);};});
</script>
<div class="camera">
<h2>PotatoCam · OV7691 · TEST 3</h2>
{#if playing}<img src={src} alt="Strumień kamery" width="640" height="480" on:error={failed}/>{/if}
<div><button on:click={start} disabled={busy||playing}>Podgląd</button> <button on:click={stop} disabled={busy||!playing}>Zatrzymaj (VLC)</button></div>
<fieldset><legend>Ustawienia obrazu i transmisji</legend>
<label>Docelowy JPEG <select bind:value={quality}><option value={0}>8–16 KiB (szybkość)</option><option value={1}>12–24 KiB (balans)</option><option value={2}>16–30 KiB (jakość)</option></select></label>
<label><input type="checkbox" bind:checked={adaptive}/> Adaptacyjna kompresja</label>
<label><input type="checkbox" bind:checked={lowLatency}/> TCP_NODELAY</label>
<label><input type="checkbox" bind:checked={mirror}/> Lustro</label>
<button on:click={apply} disabled={busy}>Zastosuj i wznów</button>
<small>VGA 640×480. Ustawienia RAM; restart przywraca domyślne. Jeden odbiorca obrazu.</small><p>{status}</p>
</fieldset>
<fieldset><legend>Statystyki sesji</legend>
<p>{stats.active?'Aktywna':'Nieaktywna / ostatnia sesja'} · FPS {stats.ms?(num(stats.sent)*1000/stats.ms).toFixed(2):'–'} · kb/s {stats.ms?(num(stats.bytes)*8/stats.ms).toFixed(0):'–'}</p>
<p>Wysłane {num(stats.sent)} · Bufor {num(stats.buf)} · DMA {num(stats.dma)} · JPEG {num(stats.jpg)} · Starsze {num(stats.stale)}</p>
<p>Restarty {num(stats.resets)} · Wysyłanie {stats.sent?(num(stats.send_ms)/stats.sent).toFixed(1):'–'} ms/kl. · Cel JPEG {num(stats.target)/1024} KiB · TCP_NODELAY {stats.nodelay?'OK':'nieaktywny'}</p>
<small>URL VLC: {typeof location!=='undefined'?location.origin+'/stream':'/stream'}</small>
</fieldset></div>
<style>.camera{display:flex;flex-direction:column;align-items:center;gap:.65rem;}img{max-width:100%;height:auto;}fieldset{width:min(95%,640px);box-sizing:border-box;}label,small{display:block;margin:.55rem 0;}button,select{padding:.4rem;}</style>