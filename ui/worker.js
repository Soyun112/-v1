"use strict";

importScripts("./engine.js");

let log = [];
const ready = createEngine({
  print: (text) => log.push(text),
  printErr: (text) => log.push(text)
});

function call(engine, name, args) {
  log = [];
  const ptr = engine.ccall(name, "number", args.map(() => "string"), args);
  const text = engine.UTF8ToString(ptr);
  engine.ccall("web_free", null, ["number"], [ptr]);
  const result = JSON.parse(text);
  result.log = log.join("\n");
  return result;
}

self.onmessage = async (event) => {
  const { id, name, args } = event.data;
  try {
    const engine = await ready;
    self.postMessage({ id, result: call(engine, name, args) });
  } catch (err) {
    self.postMessage({ id, error: String((err && err.message) || err) });
  }
};
