const fs = require("fs");
const MarkdownIt = require("markdown-it");
const footnote = require("markdown-it-footnote");

// VSCode Markdown preview uses markdown-it with html enabled, typographer off,
// linkify controlled by previewLinkify (default on), plus a footnote plugin.
const md = new MarkdownIt({ html: true, linkify: true, typographer: false, breaks: false });
md.use(footnote);

const docs = JSON.parse(fs.readFileSync(0, "utf8"));
process.stdout.write(JSON.stringify(docs.map((doc) => md.render(doc))));
