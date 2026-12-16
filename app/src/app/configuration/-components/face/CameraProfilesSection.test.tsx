import { expect, test } from "bun:test";
import { renderToStaticMarkup } from "react-dom/server";
import { FormProvider, useForm } from "react-hook-form";
import { makeConfig } from "@/lib/configFixture";
import type { BiopassConfig } from "@/types/config";
import { CameraProfilesSection } from "./CameraProfilesSection";

const devices = ["a", "b"].map((name, index) => ({
  path: `/dev/v4l/by-id/${name}`,
  node: `/dev/video${index}`,
  aliases: [`/dev/v4l/by-id/${name}`, `/dev/video${index}`],
  name: `Cam ${name}`,
  label: `Cam ${name}`,
  details: "",
}));

type Profiles = BiopassConfig["methods"]["face"]["camera_profiles"];

function Section({ profiles }: { profiles: Profiles }) {
  const config = makeConfig();
  config.methods.face.camera_profiles = profiles;
  const form = useForm<BiopassConfig>({ defaultValues: config });
  return (
    <FormProvider {...form}>
      <CameraProfilesSection videoDevices={devices} />
    </FormProvider>
  );
}

const count = (html: string, part: string) => html.split(part).length - 1;

test("each profile gets a numbered camera, an IR camera and its buttons", () => {
  const html = renderToStaticMarkup(
    <Section
      profiles={[
        {
          camera: "/dev/v4l/by-id/a",
          ir_camera: "/dev/v4l/by-id/a",
          allow_without_ir: false,
        },
        {
          camera: "/dev/v4l/by-id/b",
          ir_camera: null,
          allow_without_ir: true,
        },
      ]}
    />,
  );
  expect(html).toContain("1. Camera");
  expect(html).toContain("2. Camera");
  expect(count(html, ">IR Camera<")).toBe(2);
  expect(count(html, 'aria-label="Remove profile"')).toBe(2);
  // Only the first can't move up, only the last can't move down.
  expect(count(html, 'aria-label="Move up" disabled=""')).toBe(1);
  expect(count(html, 'aria-label="Move down" disabled=""')).toBe(1);
  // Only profile 1 uses one device for both.
  expect(
    count(html, "IR camera is also the main camera: enrol and sign in with IR"),
  ).toBe(1);
  expect(html).toContain("Add profile");
});

test("with no profile there is only the hint and the add button", () => {
  const html = renderToStaticMarkup(<Section profiles={[]} />);
  expect(html).toContain("Add at least one.");
  expect(html).toContain("Add profile");
  expect(html).not.toContain("1. Camera");
});
