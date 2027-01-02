// SteamVR's page to change the controllers expects to be inside its own browser, which gives it «VRHTML» to talk with the
// program. In any other one it is missing and the page stays empty. Everything that matters goes through the page's own
// connection to the server; this answers the rest: nothing, but for the few things it reads.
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
})()
