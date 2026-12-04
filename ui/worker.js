// main.c를 emcc로 빌드한 wasm 엔진(engine.js)을 도는 worker
// app.js가 보낸 {id, name, args}로 web_* 함수를 호출하고 JSON 결과를 돌려줌
"use strict";

importScripts("./engine.js");

// 엔진의 printf 출력(콘솔 출력)을 모으는 버퍼
let log = [];
const ready = createEngine({
  print: (text) => log.push(text),
  printErr: (text) => log.push(text)
});

// web_* 호출: 인자는 모두 문자열, 반환은 JSON 문자열 포인터
// 읽은 뒤 web_free로 해제하고, 그동안의 printf 출력을 log로 붙임
function call(engine, name, args) {
  log = [];
  const ptr = engine.ccall(name, "number", args.map(() => "string"), args);
  const text = engine.UTF8ToString(ptr);
  engine.ccall("web_free", null, ["number"], [ptr]);
  const result = JSON.parse(text);
  result.log = log.join("\n");
  return result;
}

// 요청마다 엔진 준비를 기다린 뒤 실행, 예외는 error로 돌려줌
self.onmessage = async (event) => {
  const { id, name, args } = event.data;
  try {
    const engine = await ready;
    self.postMessage({ id, result: call(engine, name, args) });
  } catch (err) {
    self.postMessage({ id, error: String((err && err.message) || err) });
  }
};
