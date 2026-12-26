import { expect, it } from "vitest";
import {
  blocksRefill,
  requestRefillCancellation,
  acknowledgeBoxCommand,
  pendingBoxCommands,
  type BoxCommand,
} from "./box-control";
import type { DeviceStatusPayload } from "./medication";

const command: BoxCommand = {
  id: "00000000-0000-4000-8000-000000000001",
  sequence: 1,
  type: "capture_empty",
  compartment: 1,
  scheduledDate: "2026-12-10",
  refillId: "00000000-0000-4000-8000-000000000002",
  tolerance: 0.05,
  automatic: false,
};
const state = (): DeviceStatusPayload => ({
  led: "on",
  load_cells: {},
  box_control: {
    "1": {
      command,
      refill: {
        id: command.refillId!,
        date: command.scheduledDate,
        stage: "empty_pending",
        tolerance: 0.05,
        automatic: false,
      },
    },
  },
});
const ack = {
  type: "box_command_ack" as const,
  deviceId: "00000000-0000-4000-8000-000000000003",
  commandId: command.id,
  compartment: 1,
  scheduledDate: command.scheduledDate,
  ok: true,
  emptyGrams: -0.223,
};

it("keeps a command pending until its matching device acknowledgement and preserves telemetry", () => {
  const before = state();
  expect(pendingBoxCommands(before)).toEqual([command]);
  expect(acknowledgeBoxCommand(before, { ...ack, commandId: command.refillId! })).toBeNull();
  expect(acknowledgeBoxCommand(before, { ...ack, scheduledDate: "2026-12-11" })).toBeNull();
  const after = acknowledgeBoxCommand(before, ack)!;
  expect(after.led).toBe("on");
  expect(after.box_control?.["1"]?.refill).toMatchObject({
    stage: "empty_ready",
    emptyGrams: -0.223,
  });
  expect(pendingBoxCommands(after)).toEqual([]);
  expect(acknowledgeBoxCommand(after, ack)).toEqual(after);
});

it("does not mark a failed or incomplete measurement ready", () => {
  const failed = acknowledgeBoxCommand(state(), { ...ack, ok: false, error: "READING_UNSTABLE" })!;
  expect(failed.box_control?.["1"]?.error).toBe("READING_UNSTABLE");
  expect(failed.box_control?.["1"]?.refill?.stage).toBe("empty_pending");
  expect(pendingBoxCommands(failed)).toEqual([]);
  expect(acknowledgeBoxCommand(state(), { ...ack, emptyGrams: undefined })).toBeNull();
});

it("completes a refill only from the loaded-capture command with all measurements present", () => {
  const before = state();
  before.box_control!["1"]!.command = { ...command, type: "capture_loaded" };
  before.box_control!["1"]!.refill!.stage = "fill_pending";
  expect(acknowledgeBoxCommand(before, ack)).toBeNull();
  const after = acknowledgeBoxCommand(before, { ...ack, loadedGrams: 0.377, totalGrams: 0.6 })!;
  expect(after.box_control?.["1"]?.refill).toMatchObject({
    stage: "ready",
    totalGrams: 0.6,
    automatic: false,
  });
});

it("confirms only the acknowledged channel and date while leaving another channel pending", () => {
  const before = state();
  before.box_control!["1"]!.command = { ...command, type: "confirm_taken" };
  before.box_control!["2"] = { command: { ...command, id: command.refillId!, compartment: 2 } };
  const after = acknowledgeBoxCommand(before, ack)!;
  expect(pendingBoxCommands(after).map((item) => item.compartment)).toEqual([2]);
});

it("expires captures but preserves future commands and real confirmations", () => {
  expect(blocksRefill({ command }, "2026-12-11")).toBe(false);
  expect(blocksRefill({ command }, "2026-12-09")).toBe(true);
  const confirm = { ...command, type: "confirm_taken" as const };
  expect(blocksRefill({ command: confirm }, "2026-12-11")).toBe(true);
  expect(blocksRefill({ command: { ...confirm, testOnly: true } }, "2026-12-11")).toBe(false);
});

it.each([false, true])("cancels only the matching refill after ACK (test=%s)", (testOnly) => {
  const before = state();
  const channel = before.box_control!["1"]!;
  const refill = channel.refill!;
  Object.assign(refill, { stage: "ready", testOnly, emptyGrams: 2, loadedGrams: 3, totalGrams: 1 });
  channel.acknowledgedId = command.id;
  const id = "00000000-0000-4000-8000-000000000004";
  const cancel = (round = refill.id, test = testOnly) =>
    requestRefillCancellation(channel, 1, refill.date, round, test, id, refill.date);
  expect(() => cancel(id)).toThrow("BOX_CONTROL_CONFLICT");
  expect(() => cancel(refill.id, !testOnly)).toThrow("BOX_CONTROL_CONFLICT");
  before.box_control!["1"] = cancel();
  expect(pendingBoxCommands(before)).toMatchObject([
    { type: "cancel_refill", sequence: 2, testOnly },
  ]);
  expect(acknowledgeBoxCommand(before, ack)).toBeNull();
  expect(
    acknowledgeBoxCommand(before, { ...ack, commandId: id, ok: false })!.box_control!["1"]!.refill
      ?.stage,
  ).toBe("ready");
  const after = acknowledgeBoxCommand(before, { ...ack, commandId: id })!;
  expect(after.box_control!["1"]!.refill).toMatchObject({
    stage: "cancelled",
    id: refill.id,
    testOnly,
  });
  expect(after.box_control!["1"]!.refill?.loadedGrams).toBeUndefined();
  expect(acknowledgeBoxCommand(after, { ...ack, commandId: id })).toEqual(after);
  expect(pendingBoxCommands(after)).toEqual([]);
});
