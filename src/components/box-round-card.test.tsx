import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { beforeEach, expect, it, vi } from "vitest";
import { BoxRoundCard } from "./box-round-card";
import { confirmBoxRound, setBoxRefill } from "@/lib/box-control.functions";
import type { Device, Dose } from "@/lib/medication";

vi.mock("@tanstack/react-start", () => ({ useServerFn: (fn: unknown) => fn }));
vi.mock("@/lib/i18n", () => ({ useI18n: () => ({ t: (key: string) => key, lang: "en" }) }));
vi.mock("@/lib/mqtt-session", () => ({ useMqttSession: () => ({ connections: {} }) }));
vi.mock("@/lib/box-control.functions", () => ({ confirmBoxRound: vi.fn(), setBoxRefill: vi.fn() }));
const device = {
  id: "00000000-0000-4000-8000-000000000001",
  name: "Box A",
  mode: "real",
  last_status: {},
} as Device;
const doses = ["Ome", "Zinc"].map((name, index) => ({
  key: String(index),
  date: "2026-12-10",
  status: "pending",
  log: null,
  dueNow: false,
  medicine: { id: String(index), name, device_id: device.id, pills_per_dose: 1, color: "blue" },
  schedule: { dose_time: "08:00", box_slot: "morning_before" },
})) as Dose[];
function mount(box = device) {
  return render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { mutations: { retry: false } } })}
    >
      <BoxRoundCard device={box} compartment={1} date="2026-12-10" doses={doses} />
    </QueryClientProvider>,
  );
}
beforeEach(() => {
  vi.resetAllMocks();
  vi.spyOn(window, "confirm").mockReturnValue(true);
  vi.mocked(confirmBoxRound).mockResolvedValue({ confirmed: 2 });
  vi.mocked(setBoxRefill).mockResolvedValue({ refillId: "00000000-0000-4000-8000-000000000002" });
});
it("shows all medicines and confirms the whole round with one server action", async () => {
  mount();
  expect(screen.getByText("Ome")).toBeInTheDocument();
  expect(screen.getByText("Zinc")).toBeInTheDocument();
  expect(screen.getAllByRole("button", { name: "boxMarkAllTaken" })).toHaveLength(1);
  fireEvent.click(screen.getByRole("button", { name: "boxMarkAllTaken" }));
  await waitFor(() =>
    expect(confirmBoxRound).toHaveBeenCalledWith({
      data: { deviceId: device.id, compartment: 1, date: "2026-12-10" },
    }),
  );
});
it("starts refill with automatic weight confirmation off and requires a device response", async () => {
  mount();
  fireEvent.click(screen.getByRole("button", { name: "boxRefill" }));
  expect(screen.getByRole("checkbox")).not.toBeChecked();
  fireEvent.click(screen.getByRole("button", { name: "refillCaptureEmpty" }));
  await waitFor(() =>
    expect(setBoxRefill).toHaveBeenCalledWith({
      data: expect.objectContaining({
        action: "start",
        automatic: false,
        compartment: 1,
        date: "2026-12-10",
      }),
    }),
  );
  expect(screen.queryByRole("button", { name: "refillFinish" })).not.toBeInTheDocument();
});
it("distinguishes a saved confirmation from acknowledgement by the actual box", () => {
  mount({
    ...device,
    last_status: {
      box_control: {
        "1": {
          command: {
            id: "00000000-0000-4000-8000-000000000003",
            sequence: 1,
            type: "confirm_taken",
            compartment: 1,
            scheduledDate: "2026-12-10",
          },
        },
      },
    },
  });
  expect(screen.getByText("boxDeviceSyncPending")).toBeInTheDocument();
  expect(screen.queryByText("boxDeviceConfirmed")).not.toBeInTheDocument();
});
