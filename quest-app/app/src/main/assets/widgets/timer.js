// Focus timer: 25 minutes of work, then a short break. Start, pause and reset with its buttons.
widget({ name: "Focus", size: "small" })

const WORK = 25 * 60
let left = WORK
let running = false

const two = (n) => String(n).padStart(2, "0")

function draw() {
  show(column(
    label("Focus"),
    number(two(Math.floor(left / 60)) + ":" + two(left % 60), { size: "big" }),
    row(
      button(running ? "Pause" : "Start", () => { running = !running; draw() }, { primary: !running }),
      button("Reset", () => { running = false; left = WORK; draw() })
    )
  ))
}

every(1, () => {
  if (running && left > 0) left--
  if (left === 0) running = false
  draw()
})
