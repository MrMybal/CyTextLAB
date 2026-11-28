# Build the offline manual

Use Node.js 22 or later and a local [CyDoc](https://github.com/MrMybal/CyDoc) checkout. Build CyDoc and create its package with `npm ci` and `npm pack` from that checkout. Install the resulting local archive into this workspace with `npm install --prefix .CyDocBuild --no-save /path/to/cydoc-0.2.0.tgz`. Use CyDoc 0.2.0 from commit `9837f81`. Both commands below regenerate the public export.

From the CyTextLab root, rebuild and validate the export.

```sh
node .CyDocBuild/node_modules/cydoc/tools/cli.mjs build .CyDocBuild/cydoc.config.json
node .CyDocBuild/node_modules/cydoc/tools/cli.mjs check .CyDocBuild/cydoc.config.json
```

Update the English source and the matching French page before regenerating `Documentation/`. Install the complete generated folder with the desktop application.
