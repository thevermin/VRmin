// Battery: how much charge the headset has left.
widget({ name: "Battery", size: "small", permissions: ["battery"] })

every(10, () => {
  const b = vrmin.battery()
  show(column(
    label("Battery"),
    row(text("Headset"), number(b.headset + "%", { size: "small" })),
    bar(b.headset / 100),
    text(b.charging ? "Charging" : "On battery", { dim: true })
  ))
})
