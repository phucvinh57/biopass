import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { DownloadProgress } from "./AddModelDialog";

const bar = (downloaded: number, total: number | null) =>
  renderToStaticMarkup(
    <DownloadProgress progress={{ id: "m", downloaded, total }} />,
  );

test("a known total shows the percent and a bar that wide", () => {
  const html = bar(50, 200);
  expect(html).toContain("width:25%");
  expect(html).toContain(">25%</p>");
});

test("an unknown total shows megabytes and a full bar", () => {
  const html = bar(2_500_000, null);
  expect(html).toContain("width:100%");
  expect(html).toContain(">2.5 MB</p>");
});
