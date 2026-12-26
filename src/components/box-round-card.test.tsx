import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { beforeEach, expect, it, vi } from "vitest";
import { BoxRoundCard } from "./box-round-card";
import { confirmBoxRound, setBoxRefill } from "@/lib/box-control.functions";
import type { Device, Dose } from "@/lib/medication";

const { scheduleRpc } = vi.hoisted(() => ({ scheduleRpc: vi.fn() }));
vi.mock("@/integrations/supabase/client", () => ({ supabase: { rpc: scheduleRpc } }));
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
  schedule: { id: "schedule-" + index, dose_time: "08:00", box_slot: "morning_before" },
})) as Dose[];
function mount(box = device, rows = doses, refillOnly = false) {
  return render(
    <QueryClientProvider
      client={new QueryClient({ defaultOptions: { mutations: { retry: false } } })}
    >
      <BoxRoundCard
        device={box}
        compartment={1}
        date="2026-12-10"
        doses={rows}
        now={new Date(2026, 11, 10, 10)}
        refillOnly={refillOnly}
      />
    </QueryClientProvider>,
  );
}
beforeEach(() => {
  vi.resetAllMocks();
  vi.spyOn(window, "confirm").mockReturnValue(true);
  vi.mocked(confirmBoxRound).mockResolvedValue({ confirmed: 2 });
  vi.mocked(setBoxRefill).mockResolvedValue({ refillId: "00000000-0000-4000-8000-000000000002" });
});
it.each(["taken", "missed"] as const)("allows testing a %s round today", async (status) => {
  mount(
    device,
    doses.map((dose) => ({ ...dose, status })),
  );
  fireEvent.click(screen.getByRole("button", { name: "boxRefill" }));
  fireEvent.click(screen.getByRole("checkbox", { name: /boxTestToday/ }));
  fireEvent.click(screen.getByRole("button", { name: "refillCaptureEmpty" }));
  await waitFor(() =>
    expect(setBoxRefill).toHaveBeenCalledWith({
      data: expect.objectContaining({
        action: "start",
        date: "2026-12-10",
        testOnly: true,
        testTime: expect.stringMatching(/^\d{2}:\d{2}$/),
      }),
    }),
  );
  expect(confirmBoxRound).not.toHaveBeenCalled();
});
it("stops an active hardware test using its session id", async () => {
  const id = "00000000-0000-4000-8000-000000000002";
  mount(
    {
      ...device,
      last_status: {
        box_control: {
          "1": {
            refill: {
              id,
              date: "2026-12-10",
              stage: "ready",
              tolerance: 0.05,
              automatic: true,
              medicineKey: "[]",
              testOnly: true,
              testTime: "15:00",
              testResult: "waiting",
            },
          },
        },
      },
    },
    doses.map((dose) => ({ ...dose, status: "taken" })),
  );
  fireEvent.click(screen.getByRole("button", { name: "boxTestStop" }));
  await waitFor(() =>
    expect(confirmBoxRound).toHaveBeenCalledWith({
      data: { deviceId: device.id, compartment: 1, date: "2026-12-10", testRefillId: id },
    }),
  );
});
it.each(["pending", "missed"] as const)(
  "confirms the whole %s round with one server action",
  async (status) => {
    mount(
      device,
      doses.map((dose) => ({ ...dose, status })),
      status === "missed",
    );
    expect(screen.getByText("Ome")).toBeInTheDocument();
    expect(screen.getByText("Zinc")).toBeInTheDocument();
    expect(screen.getAllByRole("button", { name: "boxMarkAllTaken" })).toHaveLength(1);
    fireEvent.click(screen.getByRole("button", { name: "boxMarkAllTaken" }));
    await waitFor(() =>
      expect(confirmBoxRound).toHaveBeenCalledWith({
        data: { deviceId: device.id, compartment: 1, date: "2026-12-10" },
      }),
    );
  },
);
it("defaults a missed refill to tomorrow and lets the user select a later date", async () => {
  mount(
    device,
    doses.map((dose) => ({ ...dose, status: "missed" })),
    true,
  );
  const date = screen.getByLabelText("refillForDate");
  expect(date).toHaveAttribute("min", "2026-12-11");
  expect(date).toHaveValue("2026-12-11");
  fireEvent.change(date, { target: { value: "2026-12-10" } });
  expect(date).toHaveValue("2026-12-11");
  fireEvent.change(date, { target: { value: "2026-12-12" } });
  fireEvent.click(screen.getByRole("button", { name: "refillCaptureEmpty" }));
  await waitFor(() =>
    expect(setBoxRefill).toHaveBeenCalledWith({
      data: expect.objectContaining({ date: "2026-12-12", testOnly: false }),
    }),
  );
});
it.each([true, false])(
  "starts with automatic confirmation checked and submits the chosen value %s",
  async (automatic) => {
    mount();
    fireEvent.click(screen.getByRole("button", { name: "boxRefill" }));
    const checkbox = screen.getByRole("checkbox", { name: /refillAutomaticChoice/ });
    expect(checkbox).toBeChecked();
    if (!automatic) fireEvent.click(checkbox);
    fireEvent.click(screen.getByRole("button", { name: "refillCaptureEmpty" }));
    await waitFor(() =>
      expect(setBoxRefill).toHaveBeenCalledWith({
        data: expect.objectContaining({
          action: "start",
          automatic,
          compartment: 1,
          date: "2026-12-10",
        }),
      }),
    );
    expect(screen.queryByRole("button", { name: "refillFinish" })).not.toBeInTheDocument();
  },
);
it("keeps automatic confirmation off when resuming a manual refill", () => {
  mount({
    ...device,
    last_status: {
      box_control: {
        "1": {
          refill: {
            id: "00000000-0000-4000-8000-000000000002",
            date: "2026-12-10",
            stage: "empty_ready",
            tolerance: 0.05,
            automatic: false,
            medicineKey: "[]",
          },
        },
      },
    },
  });
  fireEvent.click(screen.getByRole("button", { name: "boxRefill" }));
  const checkbox = screen.getByRole("checkbox", { name: /refillAutomaticChoice/ });
  expect(checkbox).not.toBeChecked();
  expect(screen.getByRole("button", { name: "refillFinish" })).toBeInTheDocument();
  fireEvent.change(screen.getByLabelText("refillForDate"), { target: { value: "2026-12-11" } });
  expect(checkbox).toBeChecked();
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

it("hides yesterday's ready test and releases an expired capture", () => {
  mount(
    {
      ...device,
      last_status: {
        box_control: {
          "1": {
            refill: {
              id: "00000000-0000-4000-8000-000000000002",
              date: "2026-12-09",
              stage: "ready",
              testOnly: true,
              testTime: "18:00",
              tolerance: 0.1,
              automatic: true,
            },
            command: {
              id: "00000000-0000-4000-8000-000000000003",
              sequence: 1,
              type: "capture_loaded",
              compartment: 1,
              scheduledDate: "2026-12-09",
            },
          },
        },
      },
    },
    doses,
    true,
  );
  expect(screen.queryByText(/refillReady/)).not.toBeInTheDocument();
  expect(screen.getByRole("button", { name: "refillCaptureEmpty" })).toBeEnabled();
});

const setupId = "00000000-0000-4000-8000-000000000002";
function setupBox(
  testOnly: boolean,
  stage: "empty_ready" | "ready" | "cancelled",
  pending = false,
): Device {
  return {
    ...device,
    last_status: {
      box_control: {
        "1": {
          refill: {
            id: setupId,
            date: "2026-12-10",
            stage,
            testOnly,
            tolerance: 0.1,
            minimumDrop: 0.1,
            automatic: true,
            ...(testOnly && stage !== "cancelled"
              ? { testTime: "14:00", testResult: "waiting" as const }
              : {}),
          },
          ...(pending
            ? {
                command: {
                  id: "00000000-0000-4000-8000-000000000004",
                  sequence: 2,
                  type: "cancel_refill" as const,
                  refillId: setupId,
                  compartment: 1,
                  scheduledDate: "2026-12-10",
                  testOnly,
                },
              }
            : {}),
        },
      },
    },
  };
}
const closedRows = doses.map((dose) => ({ ...dose, status: "taken" as const }));
it.each([false, true])(
  "requests restart before and after loading without confirming intake (test=%s)",
  async (testOnly) => {
    for (const stage of ["empty_ready", "ready"] as const) {
      const view = mount(setupBox(testOnly, stage), testOnly ? closedRows : doses, true);
      const button = screen.getByRole("button", { name: "refillCancel" });
      vi.mocked(window.confirm).mockReturnValueOnce(false);
      fireEvent.click(button);
      expect(setBoxRefill).not.toHaveBeenCalled();
      fireEvent.click(button);
      await waitFor(() =>
        expect(setBoxRefill).toHaveBeenCalledWith({
          data: {
            deviceId: device.id,
            compartment: 1,
            date: "2026-12-10",
            action: "cancel",
            refillId: setupId,
            testOnly,
          },
        }),
      );
      expect(confirmBoxRound).not.toHaveBeenCalled();
      vi.mocked(setBoxRefill).mockClear();
      view.unmount();
    }
  },
);
it("does not allow a new capture while cancellation is pending", () => {
  mount(setupBox(false, "ready", true), doses, true);
  expect(screen.getByText("refillCancelling")).toBeInTheDocument();
  expect(screen.queryByText("refillCaptureEmpty")).not.toBeInTheDocument();
  expect(screen.queryByText("refillCancel")).not.toBeInTheDocument();
});
it("starts a fresh empty reading with the corrected test time", async () => {
  mount(setupBox(true, "cancelled"), closedRows, true);
  fireEvent.change(screen.getByLabelText("boxTestTime"), { target: { value: "16:22" } });
  fireEvent.click(screen.getByRole("button", { name: "refillCaptureEmpty" }));
  await waitFor(() =>
    expect(setBoxRefill).toHaveBeenCalledWith({
      data: expect.objectContaining({ action: "start", testOnly: true, testTime: "16:22" }),
    }),
  );
});
it("requires an explicit schedule save before restarting a regular refill", async () => {
  mount(setupBox(false, "cancelled"), doses, true);
  fireEvent.change(screen.getByLabelText("refillEditSchedule"), { target: { value: "16:22" } });
  expect(screen.getByRole("button", { name: "refillCaptureEmpty" })).toBeDisabled();
  expect(screen.getByRole("button", { name: "save" })).toBeEnabled();
  expect(screen.queryByLabelText("boxTestTime")).not.toBeInTheDocument();
  expect(scheduleRpc).not.toHaveBeenCalled();
  scheduleRpc.mockResolvedValue({ error: null });
  fireEvent.click(screen.getByRole("button", { name: "save" }));
  await waitFor(() =>
    expect(scheduleRpc).toHaveBeenCalledWith("set_box_channel_schedule", {
      _device_id: device.id,
      _box_slot: "morning_before",
      _time: "16:22",
    }),
  );
  expect(confirmBoxRound).not.toHaveBeenCalled();
});
it("allows correction when the wrong regular time already shows missed", () => {
  mount(
    setupBox(false, "ready"),
    doses.map((dose) => ({ ...dose, status: "missed" })),
    true,
  );
  expect(screen.getByRole("button", { name: "refillCancel" })).toBeEnabled();
});
