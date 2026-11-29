import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, beforeEach, expect, it, vi } from "vitest";

import { useBoxScheduleSupport } from "@/lib/box-schedules";
import { I18nProvider } from "@/lib/i18n";
import { Route } from "@/routes/_authenticated/medicines";

vi.mock("@/lib/active-box", () => ({ useActiveBox: () => ({ ownerId: "owner" }) }));
vi.mock("@/lib/box-schedules", () => ({
  useBoxScheduleSupport: vi.fn(),
  saveBoxMedicine: vi.fn(),
}));
vi.mock("@/lib/queries", () => ({
  useDevices: () => ({ data: [] }),
  useMedicines: () => ({ data: [] }),
  useSchedules: () => ({ data: [] }),
}));

beforeEach(() => {
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      unobserve() {}
      disconnect() {}
    },
  );
});

afterEach(() => vi.unstubAllGlobals());

function openAddForm(managed: boolean) {
  vi.mocked(useBoxScheduleSupport).mockReturnValue({ data: managed } as ReturnType<
    typeof useBoxScheduleSupport
  >);
  const MedicinesPage = Route.options.component!;
  render(
    <QueryClientProvider client={new QueryClient()}>
      <I18nProvider>
        <MedicinesPage />
      </I18nProvider>
    </QueryClientProvider>,
  );
  fireEvent.click(screen.getByRole("button", { name: "เพิ่มยา" }));
  return within(screen.getByRole("dialog", { name: "เพิ่มยา" }));
}

it("fills all ten medicine templates without changing stock or submitting the form", () => {
  const form = openAddForm(false);
  const templates = form.getByRole("group", { name: "ตัวอย่างยาสำหรับกรอกฟอร์ม" });
  expect(within(templates).getAllByRole("button")).toHaveLength(10);
  const stock = form.getByRole("spinbutton", { name: "จำนวนเม็ดคงเหลือ" });
  fireEvent.change(stock, { target: { value: "17" } });

  const examples = [
    ["Manidipine", "20 mg", "หลังอาหาร", ["เช้า"]],
    ["Metformin", "500 mg", "หลังอาหาร", ["เช้า"]],
    ["Simvastatin", "20 mg", "หลังอาหาร", ["เย็น"]],
    ["Aspirin", "81 mg", "หลังอาหาร", ["เช้า"]],
    ["Paracetamol", "500 mg", "หลังอาหาร", ["เช้า", "กลางวัน", "เย็น"]],
    ["Calcium carbonate", "600 mg", "หลังอาหาร", ["เช้า", "เย็น"]],
    ["Pyridostigmine", "60 mg", "หลังอาหาร", ["เย็น"]],
    ["Losartan", "50 mg", "ตามแพทย์สั่ง", ["เช้า"]],
    ["Omeprazole", "20 mg", "ก่อนอาหาร", ["เช้า"]],
    ["Sertraline", "50 mg", "หลังอาหาร", ["เช้า"]],
  ] as const;

  for (const [name, strength, food, slots] of examples) {
    const chip = form.getByRole("button", { name: `${name} ${strength}` });
    fireEvent.click(chip);
    expect(chip).toHaveAttribute("aria-pressed", "true");
    expect(form.getByRole("textbox", { name: "ชื่อยา" })).toHaveValue(name);
    expect(form.getByRole("textbox", { name: "ขนาดยา" })).toHaveValue(strength);
    expect(form.getByRole("spinbutton", { name: "เม็ดต่อครั้ง" })).toHaveValue(1);
    expect(stock).toHaveValue(17);
    expect(form.getByRole("button", { name: food })).toHaveAttribute("aria-pressed", "true");
    const times = form.getByRole("group", { name: "ช่วงเวลาที่ทาน" });
    expect(within(times).getAllByRole("button", { pressed: true })).toHaveLength(slots.length);
    for (const slot of slots) {
      expect(
        within(times).getByRole("button", { name: new RegExp(`^${slot} `), pressed: true }),
      ).toBeVisible();
    }
    expect(form.getByRole("switch", { name: "ใช้งาน" })).not.toBeChecked();
  }
});

it("uses the matching box rounds and leaves unspecified meal timing for the user to choose", () => {
  const form = openAddForm(true);
  fireEvent.click(form.getByRole("button", { name: "Paracetamol 500 mg" }));
  for (const slot of ["เช้า", "เที่ยง", "เย็น"]) {
    expect(form.getByRole("checkbox", { name: `${slot} · หลังอาหาร` })).toBeChecked();
  }
  expect(form.getByRole("textbox", { name: "หมายเหตุ" })).toHaveProperty(
    "value",
    expect.stringContaining("เมื่อปวด"),
  );

  fireEvent.click(form.getByRole("button", { name: "Omeprazole 20 mg" }));
  expect(form.getByRole("checkbox", { name: "เช้า · ก่อนอาหาร" })).toBeChecked();
  expect(form.getByRole("checkbox", { name: "เช้า · หลังอาหาร" })).not.toBeChecked();

  fireEvent.click(form.getByRole("button", { name: "Losartan 50 mg" }));
  expect(form.queryByRole("checkbox", { checked: true })).toBeNull();
  expect(form.getByRole("textbox", { name: "หมายเหตุ" })).toHaveProperty(
    "value",
    expect.stringContaining("ช่วงเช้าตามแพทย์สั่ง"),
  );
});
