// Calculator: a small four-operation calculator.
widget({ name: "Calculator", size: "small" })

let shown = "0"   // what the screen shows
let acc = null    // first number
let op = null     // pending operation
let fresh = true  // the next digit starts a new number

const ops = { "+": (a, b) => a + b, "−": (a, b) => a - b, "×": (a, b) => a * b, "÷": (a, b) => b === 0 ? NaN : a / b }

function fmt(n) {
  if (!isFinite(n)) return "Error"
  return String(Math.round(n * 1e9) / 1e9).slice(0, 12)
}

function digit(d) {
  if (fresh || shown === "0" || shown === "Error") shown = d === "." ? "0." : d
  else if (!(d === "." && shown.includes(".")) && shown.length < 12) shown += d
  fresh = false
}

function setOp(o) {
  if (op !== null && !fresh) equals()
  acc = parseFloat(shown)
  op = o
  fresh = true
}

function equals() {
  if (op === null) return
  shown = fmt(ops[op](acc, parseFloat(shown)))
  acc = null; op = null; fresh = true
}

function key(k) {
  return button(k, () => {
    if (k in ops) setOp(k)
    else if (k === "=") equals()
    else if (k === "C") { shown = "0"; acc = null; op = null; fresh = true }
    else digit(k)
    draw()
  }, { primary: k === "=" })
}

function draw() {
  show(column(
    number(shown, { size: "medium" }),
    row(key("7"), key("8"), key("9"), key("÷")),
    row(key("4"), key("5"), key("6"), key("×")),
    row(key("1"), key("2"), key("3"), key("−")),
    row(key("C"), key("0"), key("."), key("+")),
    row(key("="))
  ))
}

draw()
