// Performance: frames per second, delay and the connection with the Mac.
widget({ name: "Performance", size: "small", permissions: ["perf"] })

every(1, () => {
  const p = vrmin.perf()
  show(column(
    label("Performance"),
    row(number(p.fps), text("fps", { dim: true })),
    text(p.connected
      ? p.latency + " ms delay · " + p.mbps.toFixed(1) + " Mbps"
      : "Not connected to the Mac", { dim: true }),
    text(p.connected ? (p.usb ? "USB cable" : "Wi-Fi") : "", { dim: true })
  ))
})
