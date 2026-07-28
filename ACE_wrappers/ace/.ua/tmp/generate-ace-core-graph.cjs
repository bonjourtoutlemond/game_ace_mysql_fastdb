const fs = require("fs");
const path = require("path");
const { execFileSync } = require("child_process");

const root = "E:/ace/ACE_wrappers/ace";
const repoRoot = "E:/ace";
const uaDir = path.join(root, ".ua");
const intermediate = path.join(uaDir, "intermediate");
const commit = execFileSync("git", ["-C", repoRoot, "rev-parse", "HEAD"], { encoding: "utf8" }).trim();
const now = new Date().toISOString();

const nodes = new Map();
const edges = [];
const edgeKeys = new Set();

function slash(p) {
  return p.replace(/\\/g, "/");
}

function read(file) {
  return fs.readFileSync(path.join(root, file), "utf8");
}

function lines(file) {
  return read(file).split(/\r?\n/).length;
}

function addNode(node) {
  if (!nodes.has(node.id)) nodes.set(node.id, { tags: [], ...node });
}

function addEdge(source, target, type, label, weight = 0.5) {
  if (!nodes.has(source) || !nodes.has(target)) return;
  const key = `${source}|${target}|${type}|${label || ""}`;
  if (edgeKeys.has(key)) return;
  edgeKeys.add(key);
  edges.push({ source, target, type, label, weight });
}

function fileId(file) {
  const ext = path.extname(file).toLowerCase();
  const type = ext === ".mpc" || ext === ".mwc" || ext === ".mak" || file.includes("config") ? "config" : "file";
  return `${type}:${file}`;
}

function language(file) {
  const ext = path.extname(file).toLowerCase();
  if (ext === ".h" || ext === ".hpp") return "c++ header";
  if (ext === ".cpp" || ext === ".cxx" || ext === ".cc") return "c++";
  if (ext === ".inl") return "c++ inline";
  if (ext === ".md" || ext === ".txt") return "docs";
  if (ext === ".mpc" || ext === ".mwc" || ext === ".mak") return "build";
  return ext.replace(".", "") || "unknown";
}

function complexity(file) {
  const n = lines(file);
  if (n > 900) return "complex";
  if (n > 250) return "moderate";
  return "simple";
}

function area(file) {
  const f = file.toLowerCase();
  if (f.startsWith("os_include/") || f.startsWith("os_ns_") || f.startsWith("os_") || f.includes("config-")) return "os-adaptation";
  if (f.startsWith("ssl/")) return "ssl";
  if (f.includes("reactor") || f.includes("event_handler") || f.includes("timer_queue") || f.includes("time_value")) return "reactor";
  if (f.includes("proactor") || f.includes("asynch")) return "proactor";
  if (f.includes("sock") || f.includes("inet_addr") || f.includes("connector") || f.includes("acceptor") || f.includes("ipc") || f.includes("pipe") || f.includes("socket")) return "ipc";
  if (f.includes("task") || f.includes("thread") || f.includes("mutex") || f.includes("semaphore") || f.includes("condition") || f.includes("barrier") || f.includes("guard") || f.includes("synch")) return "concurrency";
  if (f.includes("message_block") || f.includes("message_queue") || f.includes("cdr") || f.includes("malloc") || f.includes("mem_") || f.includes("allocator")) return "memory";
  if (f.includes("service_") || f.includes("svc_") || f.includes("dynamic_service") || f.includes("module") || f.includes("stream")) return "service-config";
  if (f.includes("_t.") || f.includes("_t_") || f.includes("map") || f.includes("hash") || f.includes("array") || f.includes("containers") || f.includes("singleton")) return "containers";
  return "core";
}

function summary(file) {
  const key = path.basename(file, path.extname(file));
  const summaries = {
    Reactor: "ACE_Reactor facade，事件多路复用的核心入口，调度 handle_input/handle_output/handle_timeout 等回调。",
    Event_Handler: "ACE_Event_Handler 回调基类，定义 Reactor/Timer/Signal/Close 等事件处理接口。",
    Acceptor: "ACE_Acceptor 模板，封装被动连接建立、服务处理器创建和 Reactor 注册。",
    Connector: "ACE_Connector 模板，封装主动连接建立和服务处理器激活。",
    SOCK_Stream: "ACE_SOCK_Stream，TCP stream socket 的面向对象封装。",
    SOCK_Acceptor: "ACE_SOCK_Acceptor，监听 socket 和 accept 操作封装。",
    SOCK_Connector: "ACE_SOCK_Connector，主动 TCP connect 操作封装。",
    INET_Addr: "ACE_INET_Addr，IPv4/IPv6 地址和端口表示。",
    Task: "ACE_Task 基础设施，结合线程、消息队列和 svc() 工作循环。",
    Task_T: "ACE_Task 模板实现，用于 active object 和 pipeline 风格并发组件。",
    Message_Block: "ACE_Message_Block，ACE 的引用计数消息缓冲区，支撑队列、流和异步 IO。",
    Message_Queue: "ACE_Message_Queue，线程间消息传递和 backpressure 队列。",
    Thread_Manager: "ACE_Thread_Manager，线程创建、等待、取消、线程组和任务管理。",
    Service_Config: "ACE_Service_Config，动态服务配置和 Service Configurator 框架入口。",
    Time_Value: "ACE_Time_Value，时间值表示，广泛用于 timeout 和 timer。",
    Timer_Queue_T: "ACE_Timer_Queue_T，定时器队列模板，支撑 Reactor timeout。",
    Proactor: "ACE_Proactor facade，异步完成事件派发入口。",
    Asynch_IO: "异步 IO 操作和结果对象定义。"
  };
  if (summaries[key]) return summaries[key];
  const a = area(file);
  const areaText = {
    "os-adaptation": "OS 适配层文件，封装平台差异和系统调用包装。",
    reactor: "Reactor/事件分发相关文件，参与同步事件多路复用、事件处理器或定时器机制。",
    proactor: "Proactor/异步 IO 相关文件，参与异步操作提交和完成事件处理。",
    ipc: "IPC 和网络通信相关文件，封装 socket、地址、连接建立和 stream IO。",
    concurrency: "并发相关文件，提供线程、锁、同步原语、任务或 active object 机制。",
    memory: "内存、消息块、CDR 或缓冲区相关文件，支撑高性能数据搬运。",
    "service-config": "服务配置与动态加载相关文件，支撑 ACE Service Configurator。",
    containers: "容器、模板工具或泛型基础设施文件。",
    ssl: "ACE SSL 扩展相关文件。",
    core: "ACE 核心基础设施文件。"
  };
  return `${path.basename(file)} 是 ${areaText[a]}`;
}

function tags(file) {
  return [...new Set([language(file), area(file), path.extname(file).slice(1) || "file"])];
}

const allFiles = execFileSync("rg", ["--files", root, "-g", "*.h", "-g", "*.cpp", "-g", "*.inl"], { encoding: "utf8" })
  .split(/\r?\n/)
  .filter(Boolean)
  .map((f) => slash(path.relative(root, f)))
  .filter((f) => !f.startsWith(".ua/") && !f.includes("/.ua/"));

for (const file of allFiles) {
  addNode({
    id: fileId(file),
    type: "file",
    name: path.basename(file),
    filePath: file,
    summary: summary(file),
    tags: tags(file),
    language: language(file),
    complexity: complexity(file)
  });
}

const byBase = new Map();
for (const file of allFiles) {
  if (!byBase.has(path.basename(file))) byBase.set(path.basename(file), file);
}
for (const file of allFiles) {
  const stem = file.replace(/\.(h|cpp|inl)$/i, "");
  for (const ext of [".h", ".cpp", ".inl"]) {
    const other = stem + ext;
    if (other !== file && allFiles.includes(other)) {
      addEdge(fileId(file), fileId(other), ext === ".h" ? "depends_on" : "related", `same component: ${path.basename(stem)}`, 0.5);
    }
  }
}

const classIndex = new Map();
for (const file of allFiles) {
  let text;
  try { text = read(file); } catch { continue; }
  for (const m of text.matchAll(/(?:^|\n)\s*(?:template\s*<[^;{]+>\s*)?(?:class|struct)\s+(ACE_[A-Za-z0-9_]+)\b(?:\s*:\s*([^{;]+))?/g)) {
    const name = m[1];
    const classId = `class:${file}:${name}`;
    classIndex.set(name, classId);
    addNode({
      id: classId,
      type: "class",
      name,
      filePath: file,
      summary: `${name} 定义在 ${file}，属于 ACE 的 ${area(file)} 领域。`,
      tags: ["class", area(file), "ace-api"],
      complexity: "moderate"
    });
    addEdge(fileId(file), classId, "contains", `${path.basename(file)} defines ${name}`, 1.0);
    if (m[2]) {
      for (const base of m[2].matchAll(/\b(ACE_[A-Za-z0-9_]+)\b/g)) {
        const baseName = base[1];
        setTimeout(() => {}, 0);
      }
    }
  }
}

for (const file of allFiles) {
  let text;
  try { text = read(file); } catch { continue; }
  const from = fileId(file);
  for (const m of text.matchAll(/#\s*include\s+[<"](?:ace\/)?([^>"]+)[>"]/g)) {
    const inc = m[1].replace(/\\/g, "/");
    const target = byBase.get(path.basename(inc));
    if (target) addEdge(from, fileId(target), "imports", `includes ${inc}`, 0.7);
  }
  for (const m of text.matchAll(/(?:^|\n)\s*(?:template\s*<[^;{]+>\s*)?(?:class|struct)\s+(ACE_[A-Za-z0-9_]+)\b(?:\s*:\s*([^{;]+))?/g)) {
    const child = classIndex.get(m[1]);
    if (!child || !m[2]) continue;
    for (const base of m[2].matchAll(/\b(ACE_[A-Za-z0-9_]+)\b/g)) {
      const parent = classIndex.get(base[1]);
      if (parent) addEdge(child, parent, "inherits", `${m[1]} inherits ${base[1]}`, 0.9);
    }
  }
}

const keyFiles = new Set([
  "Reactor.h", "Reactor.cpp", "Event_Handler.h", "Acceptor.h", "Connector.h",
  "SOCK_Stream.h", "SOCK_Acceptor.h", "SOCK_Connector.h", "INET_Addr.h",
  "Task.h", "Task_T.h", "Message_Block.h", "Message_Queue.h",
  "Thread_Manager.h", "Service_Config.h", "Time_Value.h", "Timer_Queue_T.h",
  "Proactor.h", "Asynch_IO.h", "OS_NS_sys_socket.h", "OS_NS_Thread.h"
]);
for (const file of allFiles.filter((f) => keyFiles.has(path.basename(f)))) {
  const text = read(file);
  let count = 0;
  for (const m of text.matchAll(/(?:^|\n)\s*(?:ACE_INLINE\s+|virtual\s+|static\s+|int\s+|void\s+|bool\s+|ssize_t\s+|size_t\s+|long\s+|ACE_[A-Za-z0-9_:<>,*&\s]+\s+)([A-Za-z_][A-Za-z0-9_:~]*)\s*\([^;{}]*\)\s*(?:const\s*)?(?:;|\{)/g)) {
    const name = m[1].split("::").pop();
    if (!name || ["if", "for", "while", "switch", "catch", "return"].includes(name)) continue;
    const id = `function:${file}:${name}`;
    addNode({
      id,
      type: "function",
      name,
      filePath: file,
      summary: `${name} 是 ${path.basename(file)} 暴露或实现的关键 API/钩子之一。`,
      tags: ["function", area(file), "key-api"],
      complexity: "moderate"
    });
    addEdge(fileId(file), id, "contains", `${path.basename(file)} contains ${name}`, 1.0);
    if (++count >= 35) break;
  }
}

const concepts = [
  ["concept:reactor-pattern", "Reactor 模式", "同步事件多路复用模式：Reactor 等待 fd/timer/signal 事件并回调 Event_Handler。", ["file:Reactor.h", "file:Event_Handler.h"]],
  ["concept:proactor-pattern", "Proactor 模式", "异步 IO 完成事件模式：发起异步操作，完成后由 Proactor 分发结果。", ["file:Proactor.h", "file:Asynch_IO.h"]],
  ["concept:acceptor-connector", "Acceptor-Connector", "连接建立模式：Acceptor 处理被动连接，Connector 处理主动连接，二者创建 service handler。", ["file:Acceptor.h", "file:Connector.h"]],
  ["concept:active-object", "Active Object / Task", "ACE_Task 把消息队列、线程和 svc() 工作循环组合成主动对象。", ["file:Task.h", "file:Task_T.h", "file:Message_Queue.h"]],
  ["concept:message-block-chain", "Message_Block 链", "ACE_Message_Block 使用引用计数和链式缓冲区承载消息、协议帧和异步 IO 数据。", ["file:Message_Block.h"]],
  ["concept:service-configurator", "Service Configurator", "通过 Service_Config、Service_Object 和动态加载实现运行时服务装配。", ["file:Service_Config.h", "file:Service_Object.h"]],
  ["concept:os-adaptation-layer", "OS 适配层", "ACE_OS 和 OS_NS_* 文件将平台系统调用统一成可移植接口。", ["file:OS_NS_sys_socket.h", "file:OS_NS_Thread.h", "file:OS_NS_unistd.h"]]
];
for (const [id, name, sum, refs] of concepts) {
  addNode({ id, type: "concept", name, summary: sum, tags: ["learning-path", "ace-concept"], complexity: "moderate" });
  for (const ref of refs) addEdge(id, ref, "documents", "study anchor", 0.5);
}
addEdge("concept:reactor-pattern", "concept:acceptor-connector", "related", "Acceptor often registers handlers with Reactor", 0.5);
addEdge("concept:active-object", "concept:message-block-chain", "related", "Task queues commonly pass Message_Block instances", 0.5);
addEdge("concept:reactor-pattern", "concept:service-configurator", "related", "Service objects can be activated around Reactor-driven event loops", 0.5);

const layerDefs = [
  ["layer:core-facade", "核心门面与基础工具", "ACE.h、宏、地址、时间、错误处理和核心基础设施。", (n) => n.type === "concept" || area(n.filePath || "") === "core"],
  ["layer:os-adaptation", "OS 适配层", "OS_NS_*、os_include 和 config-* 将平台差异封装到统一 API。", (n) => area(n.filePath || "") === "os-adaptation"],
  ["layer:reactor-event-loop", "Reactor 事件循环", "Reactor、Event_Handler、Timer_Queue 和各平台 Reactor 实现。", (n) => area(n.filePath || "") === "reactor" || n.id === "concept:reactor-pattern"],
  ["layer:proactor-async-io", "Proactor 异步 IO", "Proactor、Asynch_IO 和异步 accept/connect/read/write 组件。", (n) => area(n.filePath || "") === "proactor" || n.id === "concept:proactor-pattern"],
  ["layer:ipc-networking", "IPC 与网络通信", "SOCK、INET_Addr、Acceptor、Connector、Pipe、IPC 等连接与通信封装。", (n) => area(n.filePath || "") === "ipc" || n.id === "concept:acceptor-connector"],
  ["layer:concurrency", "线程与同步", "Thread_Manager、Task、Guard、Mutex、Semaphore、Condition 等并发构件。", (n) => area(n.filePath || "") === "concurrency" || n.id === "concept:active-object"],
  ["layer:memory-messages", "内存与消息", "Message_Block、Message_Queue、CDR、Allocator 和内存管理。", (n) => area(n.filePath || "") === "memory" || n.id === "concept:message-block-chain"],
  ["layer:service-config", "服务配置与动态加载", "Service_Config、Service_Object、Dynamic_Service、Module/Stream 相关机制。", (n) => area(n.filePath || "") === "service-config" || n.id === "concept:service-configurator"],
  ["layer:containers-templates", "容器与模板工具", "Map、Hash、Array、Singleton、各类 *_T 模板基础设施。", (n) => area(n.filePath || "") === "containers"],
  ["layer:optional-integrations", "可选集成", "SSL、Qt/Fox/Tk/Xt Reactor、QoS、Compression 等扩展目录。", (n) => ["ssl"].includes(area(n.filePath || "")) || /^(QtReactor|FoxReactor|TkReactor|XtReactor|FlReactor|QoS|Compression)\//.test(n.filePath || "")]
];
const assigned = new Set();
const layers = layerDefs.map(([id, name, description, pred]) => {
  const nodeIds = [...nodes.values()].filter(pred).map((n) => n.id).filter((id) => !assigned.has(id));
  nodeIds.forEach((id) => assigned.add(id));
  return { id, name, description, nodeIds };
});
const leftovers = [...nodes.values()].filter((n) => ["file", "config", "document", "service", "pipeline", "table", "schema", "resource", "endpoint", "concept"].includes(n.type) && !assigned.has(n.id)).map((n) => n.id);
layers[0].nodeIds.push(...leftovers);

const tour = [
  { order: 1, title: "先看核心门面", description: "从 ACE.h、Time_Value 和 OS 适配层开始，理解 ACE 如何包住平台差异。", nodeIds: ["file:ACE.h", "file:Time_Value.h", "concept:os-adaptation-layer"] },
  { order: 2, title: "Reactor 主线", description: "学习 ACE_Reactor、ACE_Event_Handler 和 Timer_Queue，掌握同步事件循环。", nodeIds: ["concept:reactor-pattern", "file:Reactor.h", "file:Event_Handler.h", "file:Timer_Queue_T.h"] },
  { order: 3, title: "网络连接主线", description: "沿着 INET_Addr、SOCK_Acceptor/SOCK_Connector、SOCK_Stream 理解 TCP 封装。", nodeIds: ["concept:acceptor-connector", "file:INET_Addr.h", "file:SOCK_Acceptor.h", "file:SOCK_Connector.h", "file:SOCK_Stream.h"] },
  { order: 4, title: "Acceptor/Connector 模式", description: "看 Acceptor.h 与 Connector.h 如何把连接建立和 service handler 生命周期模板化。", nodeIds: ["file:Acceptor.h", "file:Connector.h", "concept:acceptor-connector"] },
  { order: 5, title: "Task 与消息队列", description: "看 ACE_Task、Message_Queue 和 Message_Block 如何构成 active object 与 pipeline。", nodeIds: ["concept:active-object", "file:Task.h", "file:Task_T.h", "file:Message_Queue.h", "file:Message_Block.h"] },
  { order: 6, title: "线程与同步", description: "看 Thread_Manager 与同步原语，理解 ACE 的线程组、任务管理和锁封装。", nodeIds: ["file:Thread_Manager.h", "file:Thread.h", "file:Thread_Mutex.h", "file:Guard_T.h"] },
  { order: 7, title: "异步 IO 分支", description: "再看 Proactor 和 Asynch_IO，把同步 Reactor 与异步完成模型区分开。", nodeIds: ["concept:proactor-pattern", "file:Proactor.h", "file:Asynch_IO.h"] },
  { order: 8, title: "动态服务配置", description: "最后看 Service_Config 与 Service_Object，理解 ACE 如何支持运行期服务装配。", nodeIds: ["concept:service-configurator", "file:Service_Config.h", "file:Service_Object.h"] }
];

const graph = {
  version: "1.0.0",
  project: {
    name: "ACE core library",
    languages: ["c++", "c++ header", "c++ inline"],
    frameworks: ["ACE", "C++", "Reactor", "Proactor"],
    description: "ACE_wrappers/ace 核心库学习图谱，聚焦 ACE 的事件循环、网络 IPC、线程同步、消息队列、OS 适配和服务配置机制。",
    analyzedAt: now,
    gitCommitHash: commit
  },
  nodes: [...nodes.values()],
  edges,
  layers,
  tour
};

fs.mkdirSync(intermediate, { recursive: true });
fs.writeFileSync(path.join(intermediate, "assembled-graph.json"), JSON.stringify(graph, null, 2), "utf8");
fs.writeFileSync(path.join(uaDir, "knowledge-graph.json"), JSON.stringify(graph, null, 2), "utf8");
fs.writeFileSync(path.join(uaDir, "meta.json"), JSON.stringify({
  lastAnalyzedAt: now,
  gitCommitHash: commit,
  version: "1.0.0",
  analyzedFiles: allFiles.length
}, null, 2), "utf8");
fs.writeFileSync(path.join(intermediate, "fingerprint-input.json"), JSON.stringify({
  projectRoot: root,
  sourceFilePaths: allFiles.filter((f) => /\.(h|cpp|inl)$/i.test(f)),
  gitCommitHash: commit
}, null, 2), "utf8");

const counts = graph.nodes.reduce((acc, n) => ((acc[n.type] = (acc[n.type] || 0) + 1), acc), {});
console.log(JSON.stringify({
  files: allFiles.length,
  nodes: graph.nodes.length,
  edges: graph.edges.length,
  layers: graph.layers.length,
  tour: graph.tour.length,
  nodeTypes: counts,
  output: path.join(uaDir, "knowledge-graph.json")
}, null, 2));
