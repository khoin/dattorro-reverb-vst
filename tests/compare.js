// usage: node compare.js <dir holding eel.js> <render binary>
const fs=require('fs'),path=require('path'),cp=require('child_process'),os=require('os');
const [,, harness, bin]=process.argv;
process.chdir(harness);
const load=require(path.join(harness,'eel.js'))('../DattorroReverb.jsfx');
const DEF={1:0,2:20,3:20000,4:20,5:20000,6:.5,7:.75,8:.625,9:.7,10:.5,11:.5,12:.7,13:-10.46,14:-4.44,16:0,17:5,21:20,22:20000};
const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'cmp-'));
for(const sr of [44100,48000,96000,192000]){
  const B=256,blocks=Math.ceil(sr*3/B),N=B*blocks,change=Math.floor(blocks/4);
  const inp=new Float32Array(2*N);let s=1;
  for(let i=0;i<2*N;i++){s=(s*48271)%2147483647;const t=(i%N)/sr;inp[i]=(t<.4||(t>1.2&&t<1.4))?(s/2147483647-.5):0;}
  fs.writeFileSync(tmp+'/in',Buffer.from(inp.buffer));
  cp.execFileSync(bin,[String(sr),String(B),tmp+'/in',tmp+'/out',String(change)]);
  const buf=fs.readFileSync(tmp+'/out'),out=new Float64Array(buf.buffer,buf.byteOffset,2*N);
  const p=load(sr);for(const k in DEF)p.V['slider'+k]=DEF[k];p.run.init();
  let err=0,peak=0;
  for(let b=0;b<blocks;b++){
    p.V.tempo=137;
    const set=o=>{for(const k in o)p.V['slider'+k]=o[k];};
    if(b===change)set({16:1,17:7,6:.85,2:200,3:6000,4:150,5:3000,21:300,22:9000,7:.5,10:.65,11:1.3,12:1.6,13:-3,14:-60});
    if(b===2*change)set({16:0,1:33.3,21:20,5:20000});
    p.run.block();
    for(let n=b*B;n<(b+1)*B;n++){p.V.spl0=inp[n];p.V.spl1=inp[N+n];p.run.sample();
      err=Math.max(err,Math.abs(p.V.spl0-out[n]),Math.abs(p.V.spl1-out[N+n]));peak=Math.max(peak,Math.abs(p.V.spl0));}
  }
  console.log(sr,'Hz: max difference from JSFX',err.toExponential(2),' (signal peak',peak.toFixed(2)+')');
}
fs.rmSync(tmp,{recursive:true});
