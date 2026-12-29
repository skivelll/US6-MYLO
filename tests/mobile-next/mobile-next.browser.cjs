/* Browser regression contract for Cam 5 review. Run against mobile-next.html in Chromium. */
const assert=require('assert');
function browserRegression(page){
  const errors=[];const pageErrors=[];
  page.on('console',message=>{if(message.type()==='error')errors.push(message.text());});
  page.on('pageerror',error=>pageErrors.push(String(error)));
  return page.goto('mobile-next.html').then(async()=>{
    await page.waitForFunction(()=>document.querySelectorAll('.photo').length>0);
    const initial=await page.$$eval('.photo',cards=>cards.length);
    assert.ok(initial>0,'initial render must create photo cards');
    await page.click('#select-all');
    const selected=await page.$eval('#selection-count',node=>node.textContent);
    assert.match(selected,/^[1-9]\d* выбрано$/,'select all must select a non-zero number of cards');
    assert.deepStrictEqual(errors,[],'console.error must stay empty');
    assert.deepStrictEqual(pageErrors,[],'pageerror must stay empty');
    return {initial,selected,consoleErrors:errors,pageErrors};
  });
}
module.exports={browserRegression};
