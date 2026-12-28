import React, { useMemo } from "react";
import { isTauriRuntime, openLanUrl, type TargetBoard } from "@/lib/tauri";

export interface ExtractedReleaseNotes {
  /** Whether the release markdown explicitly defines per-hardware sections. */
  hasBoardSections: boolean;
  /** Whether the currently selected board has a matching section. */
  matchedBoard: boolean;
  /** Markdown filtered for the currently selected board (intro + matched board sections). */
  boardMarkdown: string;
  /** Full raw markdown (with hidden `<!-- board:... -->` markers stripped). */
  fullMarkdown: string;
}

const BOARD_MARKER_RE = /^<!--\s*board\s*:\s*([a-z0-9_,\s-]+)\s*-->$/i;
const HEADING_RE = /^(#{1,4})\s+(.+?)\s*#*\s*$/;

function classifyBoardsFromHeading(
  headingText: string,
  explicitMarker: string | null
): TargetBoard[] | "common" | null {
  if (explicitMarker) {
    const tokens = explicitMarker
      .toLowerCase()
      .split(/[,\s]+/)
      .map((s) => s.trim())
      .filter(Boolean);
    if (tokens.includes("common") || tokens.includes("all") || tokens.includes("desktop")) {
      return "common";
    }
    const matched: TargetBoard[] = [];
    for (const tok of tokens) {
      if (tok === "keyboard" || tok === "kb") matched.push("keyboard");
      else if (tok === "knob") matched.push("knob");
      else if (tok === "receiver" || tok === "rx") matched.push("receiver");
      else if (tok === "keypad_c6" || tok === "keypad-c6" || tok === "c6") matched.push("keypad_c6");
      else if (tok === "keypad" || tok === "keypad_p4" || tok === "keypad-p4" || tok === "p4")
        matched.push("keypad");
    }
    if (matched.length > 0) return Array.from(new Set(matched));
  }

  const lower = headingText.toLowerCase();

  // Explicit C6 coprocessor section
  if (
    lower.includes("keypad_c6") ||
    lower.includes("keypad-c6") ||
    lower.includes("协处理器") ||
    lower.includes("esp32-c6") ||
    /\bc6\b/.test(lower)
  ) {
    return ["keypad_c6"];
  }

  // Keypad / P4 section
  if (
    lower.includes("磁吸小键盘") ||
    lower.includes("小键盘") ||
    lower.includes("keypad") ||
    lower.includes("esp32-p4") ||
    /\bp4\b/.test(lower)
  ) {
    if (lower.includes("主控") || lower.includes("p4")) {
      return ["keypad"];
    }
    return ["keypad", "keypad_c6"];
  }

  // Knob section
  if (lower.includes("旋钮") || /\bknob\b/.test(lower)) {
    return ["knob"];
  }

  // Receiver section
  if (lower.includes("接收器") || /\breceiver\b/.test(lower)) {
    return ["receiver"];
  }

  // Main keyboard section (checked after keypad so "小键盘" won't match "键盘")
  if (lower.includes("主键盘") || lower.includes("蓝星键盘") || /\bkeyboard\b/.test(lower)) {
    return ["keyboard"];
  }

  // Common / shared sections
  if (
    lower.includes("通用") ||
    lower.includes("概览") ||
    lower.includes("总览") ||
    lower.includes("上位机") ||
    lower.includes("桌面端") ||
    lower.includes("下载") ||
    lower.includes("烧录") ||
    lower.includes("注意") ||
    lower.includes("common") ||
    lower.includes("desktop") ||
    lower.includes("overview")
  ) {
    return "common";
  }

  return null;
}

/**
 * Parse a Release body into per-hardware sections while remaining 100% backward-compatible
 * with legacy monolithic Release notes (such as `v1.0.5_patch1`).
 */
export function extractReleaseNotesForBoard(
  rawBody: string,
  board: TargetBoard
): ExtractedReleaseNotes {
  const normalized = rawBody.replace(/\r\n/g, "\n").trim();
  const fullMarkdown = normalized
    .split("\n")
    .filter((line) => !BOARD_MARKER_RE.test(line.trim()))
    .join("\n")
    .trim();

  if (!fullMarkdown) {
    return {
      hasBoardSections: false,
      matchedBoard: false,
      boardMarkdown: "",
      fullMarkdown: "",
    };
  }

  interface Section {
    level: number;
    boards: TargetBoard[] | "common" | null;
    lines: string[];
  }

  const lines = normalized.split("\n");
  const introLines: string[] = [];
  const sections: Section[] = [];
  let current: Section | null = null;
  let pendingMarker: string | null = null;
  let inCodeFence = false;

  for (const line of lines) {
    const trimmed = line.trim();
    if (trimmed.startsWith("```")) {
      inCodeFence = !inCodeFence;
      if (current) current.lines.push(line);
      else introLines.push(line);
      continue;
    }

    if (!inCodeFence) {
      const markerMatch = trimmed.match(BOARD_MARKER_RE);
      if (markerMatch) {
        pendingMarker = markerMatch[1];
        continue;
      }

      const headingMatch = trimmed.match(HEADING_RE);
      if (headingMatch) {
        const level = headingMatch[1].length;
        const title = headingMatch[2];
        const classified = classifyBoardsFromHeading(title, pendingMarker);
        pendingMarker = null;

        // Top-level or section-level heading (## / ###) starts a new logical block
        if (level <= 3 || classified !== null) {
          current = {
            level,
            boards: classified,
            lines: [line],
          };
          sections.push(current);
          continue;
        }
      }
    }

    if (current) {
      current.lines.push(line);
    } else {
      introLines.push(line);
    }
  }

  const boardSections = sections.filter(
    (s): s is Section & { boards: TargetBoard[] } => Array.isArray(s.boards)
  );

  if (boardSections.length === 0) {
    return {
      hasBoardSections: false,
      matchedBoard: false,
      boardMarkdown: fullMarkdown,
      fullMarkdown,
    };
  }

  const matchedSections = boardSections.filter((s) => s.boards.includes(board));
  const commonSections = sections.filter((s) => s.boards === "common");

  if (matchedSections.length === 0) {
    return {
      hasBoardSections: true,
      matchedBoard: false,
      boardMarkdown: "",
      fullMarkdown,
    };
  }

  const parts: string[] = [];
  const introText = introLines.join("\n").trim();
  if (introText) {
    parts.push(introText);
  }
  for (const s of matchedSections) {
    parts.push(s.lines.join("\n").trim());
  }
  for (const s of commonSections) {
    parts.push(s.lines.join("\n").trim());
  }

  return {
    hasBoardSections: true,
    matchedBoard: true,
    boardMarkdown: parts.join("\n\n").trim(),
    fullMarkdown,
  };
}

function openExternalHref(event: React.MouseEvent<HTMLAnchorElement>, href: string) {
  if (!isTauriRuntime()) return;
  if (href.startsWith("http://") || href.startsWith("https://")) {
    event.preventDefault();
    void openLanUrl(href);
  }
}

/** Render inline Markdown tokens safely into React nodes (no dangerouslySetInnerHTML). */
function renderInlineMarkdown(text: string, keyPrefix: string): React.ReactNode[] {
  const tokenRe =
    /(`[^`]+`)|(\[([^\]]+)\]\((https?:\/\/[^\s)]+)\))|(\*\*([^*]+)\*\*)|(__([^_]+)__)|(~~([^~]+)~~)|(\*([^*]+)\*)|(https?:\/\/[^\s<>)\]]+)/g;
  const nodes: React.ReactNode[] = [];
  let lastIdx = 0;
  let match: RegExpExecArray | null;
  let idx = 0;

  while ((match = tokenRe.exec(text)) !== null) {
    if (match.index > lastIdx) {
      nodes.push(text.slice(lastIdx, match.index));
    }
    const k = `${keyPrefix}-${idx++}`;
    if (match[1]) {
      nodes.push(
        <code
          key={k}
          className="rounded bg-muted/80 px-1 py-0.5 font-mono text-[11px] text-foreground"
        >
          {match[1].slice(1, -1)}
        </code>
      );
    } else if (match[2]) {
      const label = match[3];
      const href = match[4];
      nodes.push(
        <a
          key={k}
          href={href}
          target="_blank"
          rel="noreferrer"
          onClick={(e) => openExternalHref(e, href)}
          className="font-medium text-primary underline decoration-primary/40 underline-offset-2 transition-colors hover:decoration-primary"
        >
          {label}
        </a>
      );
    } else if (match[5] || match[7]) {
      const content = match[6] ?? match[8] ?? "";
      nodes.push(
        <strong key={k} className="font-semibold text-foreground">
          {renderInlineMarkdown(content, `${k}-b`)}
        </strong>
      );
    } else if (match[9]) {
      nodes.push(
        <del key={k} className="opacity-70">
          {renderInlineMarkdown(match[10], `${k}-s`)}
        </del>
      );
    } else if (match[11]) {
      nodes.push(
        <em key={k} className="italic">
          {renderInlineMarkdown(match[12], `${k}-i`)}
        </em>
      );
    } else if (match[13]) {
      const rawUrl = match[13].replace(/[.,;:!?]+$/, "");
      const trailing = match[13].slice(rawUrl.length);
      nodes.push(
        <a
          key={k}
          href={rawUrl}
          target="_blank"
          rel="noreferrer"
          onClick={(e) => openExternalHref(e, rawUrl)}
          className="break-all text-primary underline decoration-primary/40 underline-offset-2 hover:decoration-primary"
        >
          {rawUrl}
        </a>
      );
      if (trailing) nodes.push(trailing);
    }
    lastIdx = tokenRe.lastIndex;
  }

  if (lastIdx < text.length) {
    nodes.push(text.slice(lastIdx));
  }
  return nodes;
}

type MdBlock =
  | { kind: "heading"; level: number; text: string }
  | { kind: "paragraph"; text: string }
  | { kind: "ul"; items: string[] }
  | { kind: "ol"; items: string[] }
  | { kind: "blockquote"; lines: string[] }
  | { kind: "code"; lang: string; code: string }
  | { kind: "table"; headers: string[]; rows: string[][] }
  | { kind: "hr" };

function parseMarkdownBlocks(markdown: string): MdBlock[] {
  const lines = markdown.replace(/\r\n/g, "\n").split("\n");
  const blocks: MdBlock[] = [];
  let i = 0;

  while (i < lines.length) {
    const raw = lines[i];
    const trimmed = raw.trim();

    if (!trimmed || BOARD_MARKER_RE.test(trimmed)) {
      i++;
      continue;
    }

    // Fenced code block
    if (trimmed.startsWith("```")) {
      const lang = trimmed.slice(3).trim();
      const codeLines: string[] = [];
      i++;
      while (i < lines.length && !lines[i].trim().startsWith("```")) {
        codeLines.push(lines[i]);
        i++;
      }
      if (i < lines.length) i++;
      blocks.push({ kind: "code", lang, code: codeLines.join("\n") });
      continue;
    }

    // Horizontal rule
    if (/^([-*_])\1{2,}$/.test(trimmed)) {
      blocks.push({ kind: "hr" });
      i++;
      continue;
    }

    // Heading
    const headingMatch = trimmed.match(HEADING_RE);
    if (headingMatch) {
      blocks.push({
        kind: "heading",
        level: headingMatch[1].length,
        text: headingMatch[2],
      });
      i++;
      continue;
    }

    // Markdown table
    if (
      trimmed.includes("|") &&
      i + 1 < lines.length &&
      /^\s*\|?[\s:-]+\|[\s|:-]*$/.test(lines[i + 1].trim())
    ) {
      const splitRow = (row: string) =>
        row
          .trim()
          .replace(/^\|/, "")
          .replace(/\|$/, "")
          .split("|")
          .map((c) => c.trim());
      const headers = splitRow(trimmed);
      i += 2;
      const rows: string[][] = [];
      while (i < lines.length && lines[i].trim().includes("|")) {
        rows.push(splitRow(lines[i]));
        i++;
      }
      blocks.push({ kind: "table", headers, rows });
      continue;
    }

    // Blockquote
    if (trimmed.startsWith(">")) {
      const qLines: string[] = [];
      while (i < lines.length && lines[i].trim().startsWith(">")) {
        qLines.push(lines[i].trim().replace(/^>\s?/, ""));
        i++;
      }
      blocks.push({ kind: "blockquote", lines: qLines });
      continue;
    }

    // Unordered list
    if (/^[-*+]\s+/.test(trimmed)) {
      const items: string[] = [];
      while (i < lines.length) {
        const lt = lines[i].trim();
        if (/^[-*+]\s+/.test(lt)) {
          items.push(lt.replace(/^[-*+]\s+/, ""));
          i++;
        } else if (
          items.length > 0 &&
          lines[i].startsWith("  ") &&
          lt.length > 0 &&
          !HEADING_RE.test(lt)
        ) {
          items[items.length - 1] += ` ${lt}`;
          i++;
        } else {
          break;
        }
      }
      blocks.push({ kind: "ul", items });
      continue;
    }

    // Ordered list
    if (/^\d+\.\s+/.test(trimmed)) {
      const items: string[] = [];
      while (i < lines.length && /^\d+\.\s+/.test(lines[i].trim())) {
        items.push(lines[i].trim().replace(/^\d+\.\s+/, ""));
        i++;
      }
      blocks.push({ kind: "ol", items });
      continue;
    }

    // Paragraph
    const pLines: string[] = [];
    while (i < lines.length) {
      const lt = lines[i].trim();
      if (
        !lt ||
        lt.startsWith("```") ||
        HEADING_RE.test(lt) ||
        /^[-*+]\s+/.test(lt) ||
        /^\d+\.\s+/.test(lt) ||
        lt.startsWith(">") ||
        /^([-*_])\1{2,}$/.test(lt)
      ) {
        break;
      }
      pLines.push(lt);
      i++;
    }
    blocks.push({ kind: "paragraph", text: pLines.join(" ") });
  }

  return blocks;
}

export function ReleaseNotesMarkdown({ markdown }: { markdown: string }) {
  const blocks = useMemo(() => parseMarkdownBlocks(markdown), [markdown]);

  if (blocks.length === 0) return null;

  return (
    <div className="space-y-2 text-xs leading-5 text-muted-foreground">
      {blocks.map((block, idx) => {
        switch (block.kind) {
          case "heading": {
            const cls =
              block.level <= 2
                ? "border-b border-border/60 pb-1 pt-1 text-[13px] font-semibold text-foreground"
                : "pt-1 text-xs font-semibold text-foreground";
            return (
              <div key={idx} className={cls}>
                {renderInlineMarkdown(block.text, `h-${idx}`)}
              </div>
            );
          }
          case "paragraph":
            return (
              <p key={idx} className="leading-5">
                {renderInlineMarkdown(block.text, `p-${idx}`)}
              </p>
            );
          case "ul":
            return (
              <ul key={idx} className="list-disc space-y-1 pl-4">
                {block.items.map((item, j) => (
                  <li key={j} className="leading-5">
                    {renderInlineMarkdown(item, `ul-${idx}-${j}`)}
                  </li>
                ))}
              </ul>
            );
          case "ol":
            return (
              <ol key={idx} className="list-decimal space-y-1 pl-4">
                {block.items.map((item, j) => (
                  <li key={j} className="leading-5">
                    {renderInlineMarkdown(item, `ol-${idx}-${j}`)}
                  </li>
                ))}
              </ol>
            );
          case "blockquote":
            return (
              <blockquote
                key={idx}
                className="border-l-2 border-primary/50 bg-muted/35 py-1 pl-3 pr-2 text-muted-foreground"
              >
                {block.lines.map((line, j) => (
                  <p key={j}>{renderInlineMarkdown(line, `bq-${idx}-${j}`)}</p>
                ))}
              </blockquote>
            );
          case "code":
            return (
              <pre
                key={idx}
                className="overflow-x-auto rounded-lg border border-border/70 bg-slate-950/90 p-2.5 font-mono text-[11px] leading-4 text-slate-200"
              >
                <code>{block.code}</code>
              </pre>
            );
          case "table":
            return (
              <div key={idx} className="overflow-x-auto rounded-lg border border-border/70">
                <table className="w-full text-left text-[11px]">
                  <thead className="border-b border-border/70 bg-muted/40 text-foreground">
                    <tr>
                      {block.headers.map((h, j) => (
                        <th key={j} className="px-2.5 py-1.5 font-semibold">
                          {renderInlineMarkdown(h, `th-${idx}-${j}`)}
                        </th>
                      ))}
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-border/50">
                    {block.rows.map((row, r) => (
                      <tr key={r}>
                        {row.map((cell, c) => (
                          <td key={c} className="px-2.5 py-1.5">
                            {renderInlineMarkdown(cell, `td-${idx}-${r}-${c}`)}
                          </td>
                        ))}
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            );
          case "hr":
            return <hr key={idx} className="border-border/60" />;
        }
      })}
    </div>
  );
}
