const fs = require("fs");
const path = require("path");

const dbPath = process.argv[2];
if (!dbPath) {
  console.error("Usage: node patch_compile_commands.cjs <compile_commands.json>");
  process.exit(1);
}

const includeEnv = process.env.INCLUDE || "";
const includeDirs = includeEnv
  .split(";")
  .map((p) => p.trim())
  .filter(Boolean)
  .filter((p) => fs.existsSync(p));

if (includeDirs.length === 0) {
  console.error("No INCLUDE directories found. Run this after vcvars64.bat.");
  process.exit(1);
}

const db = JSON.parse(fs.readFileSync(dbPath, "utf8"));
for (const entry of db) {
  if (!entry.command || entry.command.includes("/imsvc")) {
    continue;
  }

  const includeFlags = includeDirs
    .map((dir) => `/imsvc"${dir.replace(/\\/g, "/")}"`)
    .join(" ");

  const marker = " -c ";
  if (entry.command.includes(marker)) {
    entry.command = entry.command.replace(marker, ` ${includeFlags}${marker}`);
  } else {
    entry.command += ` ${includeFlags}`;
  }
}

fs.writeFileSync(dbPath, JSON.stringify(db, null, 2), "utf8");
console.log(`Patched ${db.length} compile commands with ${includeDirs.length} MSVC/Windows SDK include directories.`);
