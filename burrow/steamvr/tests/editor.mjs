// SteamVR's page to change the controllers, in a browser: what it says, and what it couldn't get.  editor.mjs <address>
import { chromium } from 'playwright'
const browser = await chromium.launch(), page = await browser.newPage({ viewport: { width: 1600, height: 1000 } })
page.on('console', m => console.log('editor: console', m.type(), m.text().slice(0, 300)))
page.on('pageerror', e => console.log('editor: error', String(e).slice(0, 400)))
page.on('response', r => r.status() >= 400 && console.log('editor:', r.status(), r.url()))
page.on('websocket', w => { console.log('editor: socket', w.url()); w.on('close', () => console.log('editor: socket closed')) })
page.on('websocket', w => w.on('framereceived', f => /upload|save|select_config|error/i.test(String(f.payload).slice(0, 400)) && console.log('editor: got', String(f.payload).replace(/\s+/g, ' ').slice(0, 500))))
if (process.env.SAVE) await page.route('**/input/*.action', async r => {
  let body = r.request().postData() || ''
  if (r.request().url().includes('savebinding')) body = body.replace(/(save_type=(?:%22)?)(autosave|personal)/, '$1' + process.env.SAVE).replace(/("save_type":")(autosave|personal)/, '$1' + process.env.SAVE)
  const a = await r.fetch({ postData: body }); const t = await a.text()
  console.log('editor: sent', r.request().url().split('/').pop(), body.slice(0, 260), '=>', a.status(), t.replace(/\s+/g, ' ').slice(0, 400)); await r.fulfill({ response: a, body: t })
})
await page.goto(process.argv[2]); await page.waitForTimeout(8000)
const say = async what => console.log(`editor: ${what}:`, (await page.evaluate(() => document.body.innerText)).replace(/\s*\n\s*/g, ' | ').slice(0, 1200))
const click = async text => {
  if (text[0] === '@') { const [x, y] = text.slice(1).split(',').map(Number); await page.mouse.click(x, y); await page.waitForTimeout(2500); return say('after ' + text) }
  const b = page.getByText(new RegExp('^\\s*' + text + '\\s*$', 'i')).first(); await b.click({ timeout: 5000 }).catch(e => console.log('editor: no', text, String(e).slice(0, 120))); await page.waitForTimeout(2500); await say('after ' + text) }
const shot = n => process.argv[3] && page.screenshot({ path: `${process.argv[3]}/${n}.png` })
await say('at first'); await shot(1)
await click('game'); await shot(2)
for (const t of process.argv.slice(4)) { await click(t); await shot(3 + process.argv.indexOf(t) - 4) }
await browser.close()
