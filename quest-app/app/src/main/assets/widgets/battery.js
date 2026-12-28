// Battery: how much charge the headset and the controllers have left.
widget({ name: "Battery", size: "small", permissions: ["battery"] })

every(10, () => {
  const b = vrmin.battery()
  const rows = [label("Battery"), row(text("Headset"), number(b.headset + "%", { size: "small" })), bar(b.headset / 100)]
  // (the controllers only when the Quest reports them)
  if (b.left >= 0) rows.push(row(text("Left"), number(b.left + "%", { size: "small" })))
  if (b.right >= 0) rows.push(row(text("Right"), number(b.right + "%", { size: "small" })))
  if (b.left < 0 && b.right < 0) rows.push(text(b.charging ? "Charging" : "On battery", { dim: true }))
  show(column(...rows))
})
