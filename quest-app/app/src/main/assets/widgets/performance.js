// Performance: frames per second, delay and the connection with the Mac.
widget({ name: "Performance", size: "small", permissions: ["perf", "battery"] })

every(1, () => {
  const p = vrmin.perf()
  show(column(
    label((p.en ? "Performance" : "Rendimiento") + (p.limited ? " · ↓" : "")),
    row(number(p.fps), text("fps", { dim: true })),
    text(p.connected
      ? (p.usb ? "USB" : "Wi-Fi") + " · " + p.latency + " ms · " + p.mbps.toFixed(1) + " Mbps"
      : (p.en ? "Offline" : "Sin conexión"), { dim: true }),
    text(vrmin.battery().reading || "—", { dim: true })
  ))
})
