import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { FormProvider, useForm } from "react-hook-form";
import { makeConfig } from "@/lib/configFixture";
import type { BiopassConfig } from "@/types/config";
import { TestLoginButton } from "./TestLoginButton";

function Button() {
  const form = useForm<BiopassConfig>({ defaultValues: makeConfig() });
  return (
    <FormProvider {...form}>
      <TestLoginButton />
    </FormProvider>
  );
}

test("offers the test and says it uses saved settings", () => {
  const html = renderToStaticMarkup(<Button />);
  expect(html).toContain("Test login");
  expect(html).not.toContain('disabled=""');
  expect(html).toContain("Tests your saved settings, not unsaved changes.");
  expect(html).not.toContain("unsaved changes. Save first");
});
