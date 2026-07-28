const fs = require("fs");
const path = require("path");
const { execFileSync } = require("child_process");

const root = "E:/ace";
const uaDir = path.join(root, ".ua");
const intermediate = path.join(uaDir, "intermediate");
const commit = execFileSync("git", ["rev-parse", "HEAD"], { cwd: root, encoding: "utf8" }).trim();
const now = new Date().toISOString();

function rel(p) {
  return p.replace(/\\/g, "/");
}

function exists(relPath) {
  return fs.existsSync(path.join(root, relPath));
}

function read(relPath) {
  return fs.readFileSync(path.join(root, relPath), "utf8");
}

function countLines(relPath) {
  return read(relPath).split(/\r?\n/).length;
}

function excluded(file) {
  const f = rel(file);
  return (
    f.startsWith("ACE_wrappers/") ||
    f.startsWith("third_party/") ||
    f.startsWith("logs/") ||
    f.startsWith(".ua/") ||
    f.includes("/build/") ||
    f.includes("/bin/") ||
    f.startsWith("mmorpg_demo/data/") ||
    /\.(zip|tar\.gz|tar\.bz2|7z|obj|pdb|ilk|exp|lib|dll|exe|manifest|log|pid|fdb)$/i.test(f)
  );
}

function language(file) {
  const ext = path.extname(file).toLowerCase();
  if (ext === ".cpp" || ext === ".cc" || ext === ".cxx") return "cpp";
  if (ext === ".h" || ext === ".hpp") return "c";
  if (ext === ".cs") return "csharp";
  if (ext === ".md") return "markdown";
  if (ext === ".ps1") return "powershell";
  if (ext === ".bat") return "batch";
  if (ext === ".json") return "json";
  if (path.basename(file) === "CMakeLists.txt") return "cmake";
  return ext.replace(".", "") || "unknown";
}

function category(file) {
  const base = path.basename(file);
  const ext = path.extname(file).toLowerCase();
  if (base === "CMakeLists.txt" || ext === ".json") return "config";
  if (ext === ".md" || file.includes("/docs/")) return "docs";
  if (ext === ".ps1" || ext === ".bat") return "script";
  if ([".cpp", ".h", ".hpp", ".cs"].includes(ext)) return "code";
  return "docs";
}

function nodeType(file) {
  const cat = category(file);
  if (cat === "docs") return "document";
  if (cat === "config") return "config";
  return "file";
}

function kebab(s) {
  return s.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "");
}

function addNode(node) {
  if (!nodes.has(node.id)) nodes.set(node.id, { tags: [], ...node });
}

function addEdge(source, target, type, label, weight = 0.5) {
  if (!nodes.has(source) || !nodes.has(target)) return;
  const key = `${source}|${target}|${type}`;
  if (!edgeKeys.has(key)) {
    edgeKeys.add(key);
    edges.push({ source, target, type, label, weight });
  }
}

function fileId(file) {
  return `${nodeType(file)}:${file}`;
}

function fileSummary(file) {
  const summaries = {
    "README.md": "项目根说明，标识这是一个基于 ACE、MySQL 和 FastDB 的游戏服务器示例。",
    "mmorpg_demo/README.md": "MMORPG demo 的主要说明，描述 game/inter/dbcache/client 进程、端口、运行脚本、好友与聊天流程。",
    "mmorpg_demo/CMakeLists.txt": "CMake 构建入口，定义 demo_common、inter_server、game_server、game_client、plain_json_client 和 dbcache_server。",
    "mmorpg_demo/src/common/common.h": "共享网络与字符串工具声明，封装 ACE endpoint、行协议收发和解析函数。",
    "mmorpg_demo/src/common/common.cpp": "共享工具实现，负责 trim/split/log、ACE socket 行收发、请求响应和 endpoint 解析。",
    "mmorpg_demo/src/game/game_main.cpp": "game_server 主实现，接受客户端连接，处理文本/JSON 命令，并把登录、好友、聊天和经验请求转发到 inter/dbcache。",
    "mmorpg_demo/src/inter/inter_main.cpp": "inter_server 主实现，维护在线路由和好友缓存，统一处理跨 game_server 的社交消息分发。",
    "mmorpg_demo/src/dbcache/dbcache_main.cpp": "dbcache_server 主实现，提供玩家登录、经验更新、好友持久化、玩家列表和手动/定时 flush。",
    "mmorpg_demo/src/dbcache/fastdb_cache.cpp": "FastDB 缓存实现，处理玩家记录加载、更新、dirty 标记和批量写回 MySQL。",
    "mmorpg_demo/src/dbcache/mysql_store.cpp": "MySQL 存储实现，创建 players/friendships 表并执行玩家与好友关系 SQL 操作。",
    "mmorpg_demo/src/client/client_main.cpp": "Win32 GUI 客户端，连接 game_server，提供登录、发现玩家、好友列表和聊天 UI。",
    "mmorpg_demo/src/plain_client/plain_json_client.cpp": "不依赖 ACE 的 WinSock JSON 控制台客户端，用于脚本化测试 game_server 的 JSON 协议。",
    "mmorpg_demo/docs/json_protocol.md": "JSON line 协议文档，覆盖 login、list_players、friend_add、friend_list、say 等命令和响应。",
    "mmorpg_demo/docs/unity/UnityJsonTcpClientExample.cs": "Unity C# TCP 示例客户端，演示如何按 JSON line 协议接入 game_server。",
    "mmorpg_demo/scripts/start_demo.ps1": "启动完整 demo：MySQL、dbcache、inter、game1 和 game2，并设置 MySQL 环境变量。",
    "mmorpg_demo/scripts/stop_demo.ps1": "停止 demo 相关进程和本地 MySQL 进程。",
    "mmorpg_demo/scripts/scripted_test.ps1": "脚本化冒烟测试，连接两个 game_server 执行登录、加好友、好友列表和聊天。",
    "mmorpg_demo/scripts/start_mysql.ps1": "初始化并启动本地 MySQL 数据目录。",
    "mmorpg_demo/scripts/start_clients.ps1": "批量打开多个 GUI 客户端连接 game1/game2。",
    "mmorpg_demo/build.bat": "Windows 构建脚本，自动准备 MSVC/CMake 参数并构建 demo 可执行文件。"
  };
  if (summaries[file]) return summaries[file];
  if (file.endsWith(".md")) return "项目文档，提供背景说明、技术对比或操作参考。";
  if (file.endsWith(".ps1") || file.endsWith(".bat")) return "运行或维护脚本，辅助构建、启动、测试或停止 demo。";
  return "项目源文件，参与 ACE/MySQL/FastDB MMORPG demo 的实现。";
}

function tagsFor(file) {
  const tags = [language(file), category(file)];
  if (file.includes("game_main")) tags.push("game-server", "json-protocol");
  if (file.includes("inter_main")) tags.push("inter-server", "routing", "social");
  if (file.includes("dbcache") || file.includes("mysql_store") || file.includes("fastdb")) tags.push("persistence");
  if (file.includes("client")) tags.push("client");
  if (file.includes("scripts/")) tags.push("ops");
  return [...new Set(tags)];
}

const tracked = execFileSync("git", ["ls-files"], { cwd: root, encoding: "utf8" })
  .split(/\r?\n/)
  .filter(Boolean)
  .map(rel)
  .filter((f) => !excluded(f));

const nodes = new Map();
const edges = [];
const edgeKeys = new Set();

for (const file of tracked) {
  addNode({
    id: fileId(file),
    type: nodeType(file),
    name: path.basename(file),
    filePath: file,
    summary: fileSummary(file),
    tags: tagsFor(file),
    language: language(file),
    complexity: countLines(file) > 400 ? "complex" : countLines(file) > 120 ? "moderate" : "simple"
  });
}

const sourceFiles = tracked.filter((f) => ["cpp", "c", "csharp"].includes(language(f)));
const basenameIndex = new Map();
for (const f of sourceFiles) basenameIndex.set(path.basename(f), f);
basenameIndex.set("common.h", "mmorpg_demo/src/common/common.h");
basenameIndex.set("fastdb_cache.h", "mmorpg_demo/src/dbcache/fastdb_cache.h");
basenameIndex.set("mysql_store.h", "mmorpg_demo/src/dbcache/mysql_store.h");
basenameIndex.set("player_record.h", "mmorpg_demo/src/dbcache/player_record.h");

for (const file of sourceFiles) {
  const text = read(file);
  const from = fileId(file);
  for (const m of text.matchAll(/#include\s+"([^"]+)"/g)) {
    const inc = m[1].replace(/\\/g, "/");
    const target = basenameIndex.get(path.basename(inc));
    if (target) addEdge(from, fileId(target), "imports", `includes ${inc}`, 0.7);
  }
  const exportNames = new Set();
  for (const m of text.matchAll(/\b(?:class|struct)\s+([A-Za-z_][A-Za-z0-9_:]*)/g)) exportNames.add(`class:${m[1].split("::").pop()}`);
  for (const m of text.matchAll(/(?:^|\n)\s*(?:[A-Za-z_][\w:<>,~*&\s]+)\s+([A-Za-z_][A-Za-z0-9_:]*)\s*\([^;{}]*\)\s*(?:\{|:)/g)) {
    const name = m[1].split("::").pop();
    if (!["if", "for", "while", "switch", "catch"].includes(name)) exportNames.add(`function:${name}`);
  }
  for (const item of [...exportNames].slice(0, 24)) {
    const [kind, name] = item.split(":");
    const id = `${kind}:${file}:${name}`;
    addNode({
      id,
      type: kind,
      name,
      filePath: file,
      summary: `${name} 是 ${file} 中的${kind === "class" ? "类型/状态结构" : "函数或方法"}，参与 ${fileSummary(file)}`,
      tags: [kind, language(file)],
      complexity: "moderate"
    });
    addEdge(from, id, "contains", `${path.basename(file)} contains ${name}`, 1.0);
  }
}

const serviceNodes = [
  ["module:demo_common", "module", "demo_common", "共享库，提供 common.cpp/common.h 中的网络、日志和解析工具。"],
  ["service:game_server", "service", "game_server", "游戏服进程，监听客户端端口 5001/5002，处理登录、好友、聊天、经验和 JSON line 协议。"],
  ["service:inter_server", "service", "inter_server", "跨服社交和路由进程，监听 7000，维护在线 game_server 与好友缓存。"],
  ["service:dbcache_server", "service", "dbcache_server", "缓存与持久化进程，监听 9000，使用 FastDB 缓存玩家并写回 MySQL。"],
  ["service:game_client", "service", "game_client", "Win32 GUI 客户端，连接 game_server 进行登录、发现玩家、好友和聊天。"],
  ["service:plain_json_client", "service", "plain_json_client", "轻量 WinSock JSON 客户端，用于无 ACE 的协议验证和脚本化测试。"],
  ["resource:ACE", "resource", "ACE", "ACE 网络和线程库，为服务端/GUI 客户端提供 socket、acceptor、thread manager 和 mutex。"],
  ["resource:FastDB", "resource", "FastDB", "本地内存/文件缓存，保存玩家记录并标记 dirty 后批量 flush。"],
  ["resource:MySQL", "resource", "MySQL", "持久化数据库，保存玩家基础数据和双向好友关系。"],
  ["schema:json-line-protocol", "schema", "JSON line protocol", "game_server 支持的 JSON 行协议，覆盖 login、list_players、friend_add、friend_list、say。"],
  ["table:players", "table", "players", "MySQL 玩家表，保存 name、level、exp 和 updated_at。"],
  ["table:friendships", "table", "friendships", "MySQL 好友关系表，以 player_name/friend_name 双向存储好友边。"]
];
for (const [id, type, name, summary] of serviceNodes) {
  addNode({ id, type, name, summary, tags: [type, "architecture"], complexity: "moderate" });
}

const cmake = "config:mmorpg_demo/CMakeLists.txt";
for (const target of ["module:demo_common", "service:inter_server", "service:game_server", "service:game_client", "service:plain_json_client", "service:dbcache_server"]) {
  addEdge(cmake, target, "configures", "CMake target", 0.6);
}
const impl = {
  "module:demo_common": ["mmorpg_demo/src/common/common.cpp", "mmorpg_demo/src/common/common.h"],
  "service:inter_server": ["mmorpg_demo/src/inter/inter_main.cpp"],
  "service:game_server": ["mmorpg_demo/src/game/game_main.cpp"],
  "service:game_client": ["mmorpg_demo/src/client/client_main.cpp"],
  "service:plain_json_client": ["mmorpg_demo/src/plain_client/plain_json_client.cpp"],
  "service:dbcache_server": ["mmorpg_demo/src/dbcache/dbcache_main.cpp", "mmorpg_demo/src/dbcache/fastdb_cache.cpp", "mmorpg_demo/src/dbcache/mysql_store.cpp"]
};
for (const [svc, files] of Object.entries(impl)) {
  for (const f of files) addEdge(svc, fileId(f), "contains", "implemented by", 1.0);
}
for (const svc of ["service:game_server", "service:inter_server", "service:dbcache_server", "service:game_client"]) {
  addEdge(svc, "module:demo_common", "depends_on", "links demo_common", 0.6);
  addEdge(svc, "resource:ACE", "depends_on", "uses ACE networking/threading", 0.6);
}
addEdge("service:dbcache_server", "resource:FastDB", "writes_to", "caches player rows", 0.7);
addEdge("service:dbcache_server", "resource:MySQL", "writes_to", "persists player and friendship data", 0.7);
addEdge("resource:MySQL", "table:players", "contains", "database table", 1.0);
addEdge("resource:MySQL", "table:friendships", "contains", "database table", 1.0);
addEdge("file:mmorpg_demo/src/dbcache/mysql_store.cpp", "table:players", "defines_schema", "CREATE TABLE IF NOT EXISTS players", 0.8);
addEdge("file:mmorpg_demo/src/dbcache/mysql_store.cpp", "table:friendships", "defines_schema", "CREATE TABLE IF NOT EXISTS friendships", 0.8);
addEdge("file:mmorpg_demo/src/dbcache/fastdb_cache.cpp", "resource:FastDB", "writes_to", "dirty player cache", 0.7);

addEdge("service:game_client", "service:game_server", "calls", "text line protocol over TCP", 0.8);
addEdge("service:plain_json_client", "service:game_server", "calls", "JSON line protocol over TCP", 0.8);
addEdge("schema:json-line-protocol", "service:game_server", "routes", "handled by game_server", 0.5);
addEdge("document:mmorpg_demo/docs/json_protocol.md", "schema:json-line-protocol", "documents", "protocol examples", 0.5);
addEdge("file:mmorpg_demo/docs/unity/UnityJsonTcpClientExample.cs", "schema:json-line-protocol", "depends_on", "Unity client sends JSON commands", 0.6);
addEdge("service:game_server", "service:inter_server", "calls", "friend/social routing and online registration", 0.8);
addEdge("service:game_server", "service:dbcache_server", "calls", "login, exp, list_players", 0.8);
addEdge("service:inter_server", "service:dbcache_server", "calls", "friend add/list/check persistence", 0.8);
addEdge("service:inter_server", "service:game_server", "routes", "deliver social messages to target game_server", 0.5);

for (const doc of tracked.filter((f) => category(f) === "docs")) {
  const id = fileId(doc);
  if (doc.includes("json_protocol") || doc.includes("Unity")) addEdge(id, "schema:json-line-protocol", "documents", "protocol reference", 0.5);
  else addEdge(id, "service:game_server", "documents", "project documentation", 0.5);
}
for (const script of tracked.filter((f) => category(f) === "script")) {
  const id = fileId(script);
  if (script.includes("start_demo")) {
    for (const svc of ["service:dbcache_server", "service:inter_server", "service:game_server"]) addEdge(id, svc, "triggers", "starts process", 0.6);
  } else if (script.includes("start_clients")) {
    addEdge(id, "service:game_client", "triggers", "starts GUI clients", 0.6);
  } else if (script.includes("scripted_test")) {
    addEdge(id, "service:game_server", "tested_by", "scripted TCP smoke test", 0.5);
  } else if (script.includes("start_mysql")) {
    addEdge(id, "resource:MySQL", "triggers", "starts local MySQL", 0.6);
  } else if (script.includes("build")) {
    addEdge(id, cmake, "triggers", "runs CMake build", 0.6);
  }
}

const layerDefs = [
  ["layer:project-documentation", "项目文档", "根文档、协议说明和技术背景文档。", (n) => n.type === "document" && !n.filePath?.includes("docs/unity")],
  ["layer:build-and-operations", "构建与运维脚本", "CMake、构建脚本、启动/停止/测试脚本和本地 MySQL 管理。", (n) => n.type === "config" || n.filePath?.includes("/scripts/") || n.filePath?.endsWith(".bat")],
  ["layer:client-interfaces", "客户端接口", "Win32 GUI 客户端、plain JSON 客户端和 Unity 接入示例。", (n) => n.id.includes("client_main") || n.id.includes("plain_json_client") || n.id.includes("UnityJsonTcpClientExample") || n.id === "service:game_client" || n.id === "service:plain_json_client"],
  ["layer:shared-networking", "共享网络基础", "demo_common 与 common.* 中的 ACE socket、日志、解析和请求工具。", (n) => n.id.includes("common.") || n.id === "module:demo_common" || n.id === "resource:ACE"],
  ["layer:game-server", "游戏服", "game_server 的客户端会话、文本/JSON 协议处理和向 inter/dbcache 的业务转发。", (n) => n.id.includes("game_main") || n.id === "service:game_server" || n.id === "schema:json-line-protocol"],
  ["layer:inter-server", "跨服社交路由", "inter_server 的在线路由、好友缓存和跨 game_server 消息分发。", (n) => n.id.includes("inter_main") || n.id === "service:inter_server"],
  ["layer:dbcache-persistence", "缓存与持久化", "dbcache_server、FastDB 缓存、MySQL 存储和 players/friendships 表。", (n) => n.id.includes("dbcache") || n.id.includes("fastdb_cache") || n.id.includes("mysql_store") || n.id.includes("player_record") || ["service:dbcache_server", "resource:FastDB", "resource:MySQL", "table:players", "table:friendships"].includes(n.id)]
];
const assigned = new Set();
const layers = layerDefs.map(([id, name, description, pred]) => {
  const nodeIds = [...nodes.values()].filter(pred).map((n) => n.id).filter((id) => !assigned.has(id));
  nodeIds.forEach((id) => assigned.add(id));
  return { id, name, description, nodeIds };
});
const leftovers = [...nodes.values()].filter((n) => ["file", "config", "document", "service", "pipeline", "table", "schema", "resource", "endpoint"].includes(n.type) && !assigned.has(n.id)).map((n) => n.id);
if (leftovers.length) {
  layers[0].nodeIds.push(...leftovers);
  leftovers.forEach((id) => assigned.add(id));
}

const tour = [
  {
    order: 1,
    title: "项目入口",
    description: "从 README 和 demo README 开始，先建立进程类型、端口和运行方式的整体认识。",
    nodeIds: ["document:README.md", "document:mmorpg_demo/README.md"]
  },
  {
    order: 2,
    title: "构建目标",
    description: "查看 CMake 如何把共享库、三个服务进程和两个客户端组织起来。",
    nodeIds: [cmake, "module:demo_common", "service:game_server", "service:inter_server", "service:dbcache_server"]
  },
  {
    order: 3,
    title: "客户端到游戏服",
    description: "理解 GUI 客户端、plain JSON 客户端和 Unity 示例如何连接 game_server，并对齐 JSON line 协议。",
    nodeIds: ["service:game_client", "service:plain_json_client", "file:mmorpg_demo/src/game/game_main.cpp", "schema:json-line-protocol", "document:mmorpg_demo/docs/json_protocol.md"]
  },
  {
    order: 4,
    title: "社交流转",
    description: "沿着 friend add/list/say 路径看 game_server 如何调用 inter_server，再由 inter_server 做好友检查和跨服路由。",
    nodeIds: ["file:mmorpg_demo/src/game/game_main.cpp", "file:mmorpg_demo/src/inter/inter_main.cpp", "service:inter_server"]
  },
  {
    order: 5,
    title: "缓存与落库",
    description: "查看 dbcache_server、FastDB 缓存和 MySQL Store 如何加载玩家、写 dirty 数据并保存好友关系。",
    nodeIds: ["service:dbcache_server", "file:mmorpg_demo/src/dbcache/dbcache_main.cpp", "file:mmorpg_demo/src/dbcache/fastdb_cache.cpp", "file:mmorpg_demo/src/dbcache/mysql_store.cpp", "table:players", "table:friendships"]
  },
  {
    order: 6,
    title: "本地运行链路",
    description: "最后看启动、停止和冒烟测试脚本，确认本地环境是如何拉起 MySQL、dbcache、inter、game1/game2 和客户端的。",
    nodeIds: ["file:mmorpg_demo/scripts/start_demo.ps1", "file:mmorpg_demo/scripts/scripted_test.ps1", "file:mmorpg_demo/scripts/stop_demo.ps1"]
  }
];

const graph = {
  version: "1.0.0",
  project: {
    name: "game_ace_mysql_fastdb",
    languages: [...new Set(tracked.map(language))].sort(),
    frameworks: ["ACE", "CMake", "MySQL", "FastDB", "Win32", "PowerShell"],
    description: "一个基于 ACE 网络库、MySQL 持久化和 FastDB 缓存的 MMORPG 多进程学习 demo。",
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
fs.writeFileSync(path.join(intermediate, "fingerprint-input.json"), JSON.stringify({
  projectRoot: root,
  sourceFilePaths: sourceFiles,
  gitCommitHash: commit
}, null, 2), "utf8");
fs.writeFileSync(path.join(uaDir, "meta.json"), JSON.stringify({
  lastAnalyzedAt: now,
  gitCommitHash: commit,
  version: "1.0.0",
  analyzedFiles: tracked.length
}, null, 2), "utf8");

console.log(JSON.stringify({
  files: tracked.length,
  nodes: graph.nodes.length,
  edges: graph.edges.length,
  layers: graph.layers.length,
  tour: graph.tour.length,
  output: path.join(uaDir, "knowledge-graph.json")
}, null, 2));
