import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { SectionTitle } from "@/app/configuration/-components/SectionTitle";
import { PageHeader } from "./Page";

test("a page header shows its title, subtitle and buttons", () => {
  const html = renderToStaticMarkup(
    <PageHeader title="Title" subtitle="What this page is for">
      <button type="button">Do</button>
    </PageHeader>,
  );
  expect(html).toContain(">Title</h1>");
  expect(html).toContain(">What this page is for</p>");
  expect(html).toContain("<button");
});

test("a section title puts its icon on the given gradient", () => {
  const html = renderToStaticMarkup(
    <SectionTitle icon={<i>icon</i>} gradient="from-blue-500 to-cyan-500">
      Strategy Settings
    </SectionTitle>,
  );
  expect(html).toContain("from-blue-500 to-cyan-500");
  expect(html).toContain("bg-linear-to-br");
  expect(html).toContain("<i>icon</i></span>Strategy Settings</h2>");
});
