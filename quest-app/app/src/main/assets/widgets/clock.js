// Clock: the time and the date, in the headset's time zone.
widget({ name: "Clock", size: "small" })

const days = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"]
const months = ["January", "February", "March", "April", "May", "June", "July",
                "August", "September", "October", "November", "December"]
const two = (n) => String(n).padStart(2, "0")

every(1, () => {
  const d = new Date()
  show(column(
    label("Clock"),
    number(two(d.getHours()) + ":" + two(d.getMinutes()), { size: "big" }),
    text(days[d.getDay()] + " " + d.getDate() + " " + months[d.getMonth()], { dim: true })
  ))
})
