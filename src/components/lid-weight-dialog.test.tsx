import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { expect, it, vi } from "vitest";
import type { Device } from "@/lib/medication";
import type { MqttMessage } from "@/lib/mqtt";
import { lidSamples, passes } from "@/lib/lid-weight";
import { LidWeightDialog } from "./lid-weight-dialog";

const { save, incoming } = vi.hoisted(() => ({ save: vi.fn(), incoming: [] as MqttMessage[] }));
vi.mock("@tanstack/react-start", () => ({ useServerFn: (fn: unknown) => fn }));
vi.mock("@/lib/box-control.functions", () => ({ saveLidWeights: save }));
vi.mock("@/lib/i18n", () => ({ useI18n: () => ({ t: (key: string) => key }) }));
vi.mock("@/lib/mqtt-session", () => ({
  useMqttSession: () => ({
    connections: { box: { state: "connected" } },
    traffic: { box: { incoming } },
  }),
}));

function message(at: number, compartment: number, weight: number): MqttMessage {
  return {
    id: at,
    at,
    topic: "sensor",
    payload: JSON.stringify({ deviceId: "box", compartment, weight, isTake: false }),
    test: false,
    state: "processed",
  };
}

it("excludes earlier phases, retained messages, other boxes, unprocessed and duplicate readings", () => {
  const newest = message(30000, 1, 0.3);
  const old = message(15000, 1, 0.1);
  const reports = [
    newest,
    message(29000, 1, 0.4),
    { ...old, state: "retained" as const },
    { ...old, state: "received" as const },
    { ...old, payload: old.payload.replace("box", "second") },
    message(10000, 1, 0.2),
  ];
  expect(lidSamples(reports, "box", 10000, 30000).pairs.size).toBe(0);
  expect(lidSamples([...reports, old], "box", 10000, 30000).pairs.get(1)).toEqual({
    first: 0.1,
    last: 0.3,
  });
  expect(lidSamples([newest, old], "box", 10000, 300000).pairs.size).toBe(0);
});
it("checks repeatability separately from open weight", () => {
  const closed = { first: -1, last: -1 };
  const cycle = {
    compartment: 1,
    closed,
    open: { first: 1, last: 1 },
    returned: { first: -0.9, last: -0.9 },
  };
  expect(passes(cycle)).toBe(true);
  expect(passes({ ...cycle, open: { first: 1, last: 1.04 } })).toBe(false);
  expect(passes({ ...cycle, returned: { first: -0.89, last: -0.89 } })).toBe(false);
});
it("collects one cycle and saves only passing slots before offering refill", async () => {
  const device = { id: "box", owner_id: "owner", name: "Box", last_status: {} } as Device;
  const refill = vi.fn();
  const client = new QueryClient();
  const view = () => (
    <QueryClientProvider client={client}>
      <LidWeightDialog device={device} onRefill={refill} />
    </QueryClientProvider>
  );
  const { rerender } = render(view());
  const button = (name: string) => screen.getByRole("button", { name });
  const click = (name: string) => fireEvent.click(button(name));
  click("lidTitle");
  let now = Date.now();
  const clock = vi.spyOn(Date, "now").mockImplementation(() => now);
  try {
    for (const action of ["lidClosedAction", "lidOpenAction", "lidReturnAction"]) {
      click(action);
      const next = action === "lidReturnAction" ? "lidReview" : "lidNext";
      expect(button(next)).toBeDisabled();
      for (let i = 0; i < 12; i++) {
        now += 11000;
        const slot = (i % 6) + 1;
        incoming.unshift(
          message(
            now,
            slot,
            action === "lidOpenAction"
              ? 0.4
              : action === "lidReturnAction" && slot === 2
                ? 0.15
                : 0,
          ),
        );
      }
      rerender(view());
      click(next);
    }
    expect(screen.getByText("lidPassed 5/6")).toBeInTheDocument();
    expect(save).not.toHaveBeenCalled();
    click("lidSave");
    await waitFor(() => expect(save).toHaveBeenCalledTimes(1));
    expect(
      save.mock.calls[0]![0].data.cycles.map((c: { compartment: number }) => c.compartment),
    ).toEqual([1, 3, 4, 5, 6]);
    expect(refill).not.toHaveBeenCalled();
    fireEvent.click(await screen.findByRole("button", { name: "boxSetupRefill" }));
    expect(refill).toHaveBeenCalledOnce();
  } finally {
    clock.mockRestore();
  }
});
