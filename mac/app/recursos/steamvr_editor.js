// SteamVR's page to change the controllers expects to be inside its own browser, which gives it «VRHTML» to talk with the
// program. In any other one it is missing and the page stays empty. Everything that matters goes through the page's own
// connection to the server; this answers the rest: nothing, but for the few things it reads.
//
// It also saves each change as a file on Steam's Workshop, and Steam isn't here. The server can keep it in a file of its own
// instead (steamvr-mio/home/steamvr/input/exports), so it is asked for that, and then to use that file.
(() => {
  // (the Steam Frame's SteamVR doesn't bring the drawings of other controllers)
  addEventListener('error', e => { if (e.target.tagName === 'IMG') e.target.style.visibility = 'hidden' }, true)
  const nothing = new Proxy(function () {}, {
    get: (_, name) => name === Symbol.toPrimitive ? () => 0 : name === 'then' ? undefined : Function.prototype[name] && name !== 'name' ? Function.prototype[name] : nothing,
    apply: () => undefined,
  })
  const over = known => new Proxy(known, { get: (o, name) => name in o ? o[name] : nothing })
  const spanish = navigator.language.startsWith('es')
  let id = 1
  window.VRHTML = over({
    GetSteamLanguage: () => spanish ? 'spanish' : 'english',
    GetSystemLocale: () => navigator.language,
    SteamVRVersion: () => '2.19.7',
    IsSteamFrame: () => false,
    NextSGID: () => id++,
    VRMonitor: over({ HasVRMonitor: () => false }),
    VROverlay: over({ ThisOverlayKey: () => '', ThisOverlayHandle: () => '0' }),
    VRProperties: over({ GetBoolProperty: () => false, GetStringProperty: () => '', GetFloatProperty: () => 0, GetInt32Property: () => 0 }),
    VRPathProperties: over({ GetBoolPathProperty: () => false, GetStringPathProperty: () => '', GetInt32PathProperty: () => 0 }),
  })

  const { open, send } = XMLHttpRequest.prototype
  XMLHttpRequest.prototype.open = function (method, address, ...rest) { this.address = String(address); return open.call(this, method, address, ...rest) }
  XMLHttpRequest.prototype.send = function (body) {
    if (this.address.includes('savebinding.action') && typeof body === 'string')
      body = body.replace(/"save_type":"(autosave|personal)"/, '"save_type":"local_file"')
    return send.call(this, body)
  }
  const use = ({ app_key, controller_type, uri }) =>
    fetch('/input/selectconfig.action', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ app_key, controller_type, url: uri }) })
  window.WebSocket = class extends WebSocket {
    constructor(...all) {
      super(...all)
      this.addEventListener('message', m => {
        if (typeof m.data !== 'string' || !m.data.includes('workshop_upload_complete')) return
        for (const n of JSON.parse(m.data).notifications || [])
          if (n.type === 'workshop_upload_complete' && n.success && n.uri.startsWith('file://')) use(n)
      })
    }
  }
})()
