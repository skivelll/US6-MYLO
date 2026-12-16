// node tests/stamp.cjs — only local synthetic files and the standalone editor.
const fs=require('node:fs'),assert=require('node:assert/strict');
const {pathToFileURL}=require('node:url');
const {execFileSync}=require('node:child_process');
const {chromium}=require('../build/web-deps/node_modules/playwright-core');
const dir=fs.mkdtempSync('build/date-test-'),out='build/personal/';
fs.mkdirSync(out,{recursive:true});
const py=src=>execFileSync('python',['-c','import sys,zipfile,io\nfrom PIL import Image,ImageOps,ImageChops,ImageStat\np=sys.argv[1]+"/"\n'+src,dir]);
py("for i in range(3):\n im=Image.new('RGB',(1600,1200),(32,27,64))\n from PIL import ImageDraw\n d=ImageDraw.Draw(im)\n for y in range(840):d.line((0,y,1600,y),fill=(int(47+y*.24),int(49+y*.12),int(117-y*.03)))\n d.ellipse((640,390,960,710),fill=(255,224,165))\n for j,c in enumerate([(126,53,96),(85,39,83),(43,30,63)]):d.polygon([(0,475+j*155),(470,810+j*111),(913,613+j*197),(1600,432+j*186),(1600,1200),(0,1200)],fill=c)\n ex=Image.Exif()\n if i:ex[34665]={36867:'200'+str(i)+':04:06 23:59:12'}\n im.save(p+str(i)+'.jpg',quality=94,exif=ex)");
async function run(){
 const browser=await chromium.launch({channel:'msedge',headless:true});
 try{
 const page=await browser.newPage({viewport:{width:1440,height:1080}});
 page.setDefaultTimeout(5000);
 const issues=[];page.on('pageerror',e=>{issues.push(e.message);console.error(e.message)});
 const click=s=>page.click(s),wait=s=>page.waitForSelector(s);
 const download=async(s,name)=>{const [d]=await Promise.all([page.waitForEvent('download'),click(s)]);await d.saveAs(name)};
 const start=()=>page.goto(pathToFileURL('web/index.html').href);
 const open=async n=>{await page.setInputFiles('#file',dir+'/'+n+'.jpg');await wait('#download:enabled')};
 await start();await open(0);assert(await page.isDisabled('#stamp'));
 await click('#stampShortcut');await page.fill('#manualDay','1998-11-22');
 assert.match(await page.innerText('#stampLabel'),/'98 11 22/);
 await page.selectOption('#corner','tl');await page.fill('#size','7');
 await page.waitForTimeout(200);await download('#download',dir+'/manual.jpg');
 await click('#undo');assert.equal(await page.inputValue('#size'),'5');
 await start();await open(1);await click('[data-tool=imprint]');await click('#withTime');
 assert.match(await page.innerText('#stampLabel'),/'01 04 06 23:59/);
 for(const [i,kind] of ['digital','pixel','mono'].entries()){
  await page.selectOption('#stampStyle',String(i));await page.waitForTimeout(180);
  const src=await page.locator('#preview').evaluate(c=>c.toDataURL().split(',')[1]);
  fs.writeFileSync(dir+'/'+kind+'.png',Buffer.from(src,'base64'));
  await download('#download',out+'stamp-'+kind+'.jpg');
  if(!i){
   await page.evaluate(()=>{scrollTo(0,0);document.querySelector('.tuning').scrollTop=0});
   await page.screenshot({path:out+'stamp.png'});
  }
 }
 py("for kind in ['digital','pixel','mono']:\n a=Image.open(p+kind+'.png').convert('RGB');b=Image.open('build/personal/stamp-'+kind+'.jpg');assert b.size==(1600,1200) and not b.getexif()\n def crop(im):return im.crop((0,int(.89*im.height),im.width,im.height))\n a=crop(a);b=crop(b).resize(a.size);assert a.getextrema()[0][1]>150 and b.getextrema()[0][1]>150\n assert max(ImageStat.Stat(ImageChops.difference(a,b)).mean)<9,kind");
 page.once('dialog',d=>d.accept('Мой стиль'));await click('#keepStyle');await page.reload();
 await page.setInputFiles('#file',[dir+'/1.jpg',dir+'/2.jpg']);await click('#all');await click('#process');await wait('#download:enabled');
 await click('[data-tool=imprint]');await page.selectOption('#stampStyle',{label:'Мой стиль'});
 await download('#renderBatch',dir+'/zip.zip');
 py("z=zipfile.ZipFile(p+'zip.zip');assert len(z.namelist())==2; a,b=[Image.open(io.BytesIO(z.read(n))) for n in z.namelist()]; assert ImageChops.difference(a,b).getbbox()");
 assert.deepEqual(issues,[]);console.log('PASS unknown date, manual + EXIF date/time, undo, preset persistence, per-file batch, preview/export for 3 fonts');
 }finally{await browser.close()}
}
run().catch(e=>{console.error(e);process.exitCode=1});
