import { useEffect, useState } from "react";
import { useMutation, useQueryClient } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { CheckCircle2, Scale, TriangleAlert } from "lucide-react";
import { boxControls } from "@/lib/box-control";
import { saveLidWeights } from "@/lib/box-control.functions";
import { useI18n } from "@/lib/i18n";
import {
  compartments,
  lidSamples,
  passes,
  stable,
  type LidCycle,
  type LidSample,
} from "@/lib/lid-weight";
import type { Device } from "@/lib/medication";
import { useMqttSession } from "@/lib/mqtt-session";
import { Button } from "./ui/button";
import { Dialog, DialogContent, DialogDescription, DialogHeader, DialogTitle } from "./ui/dialog";

export function LidWeightDialog({ device, onRefill }: { device: Device; onRefill: () => void }) {
  const { t } = useI18n();
  const [open, setOpen] = useState(false);
  return (
    <>
      <Button onClick={() => setOpen(true)}>
        <Scale aria-hidden />
        {t("lidTitle")}
      </Button>
      {open && <Wizard device={device} close={() => setOpen(false)} onRefill={onRefill} />}
    </>
  );
}

const steps = ["lidPrepare", "lidOpen", "lidReturn"] as const;
const actions = ["lidClosedAction", "lidOpenAction", "lidReturnAction"] as const;
const grams = (value: number) => value.toFixed(4);

function Wizard({
  device,
  close,
  onRefill,
}: {
  device: Device;
  close: () => void;
  onRefill: () => void;
}) {
  const { t } = useI18n();
  const { traffic, connections } = useMqttSession();
  const connected = connections[device.id]?.state === "connected";
  const [targets, setTargets] = useState(compartments);
  const [scans, setScans] = useState<Map<number, LidSample>[]>([]);
  const [since, setSince] = useState<number | null>(null);
  const [now, setNow] = useState(Date.now);
  const [results, setResults] = useState<LidCycle[]>([]);
  const step = scans.length;
  const review = step === 3;
  const measuring = since !== null;
  const client = useQueryClient();
  const save = useServerFn(saveLidWeights);
  const accepted = results.filter(passes);
  const retry = results.filter((c) => !passes(c)).map((c) => c.compartment);
  const mutation = useMutation({
    mutationFn: () => save({ data: { deviceId: device.id, cycles: accepted } }),
    onSuccess: () => client.invalidateQueries({ queryKey: ["devices", device.owner_id] }),
  });
  useEffect(() => {
    if (!measuring) return;
    const id = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(id);
  }, [measuring]);
  const { latest, pairs } = lidSamples(
    traffic[device.id]?.incoming ?? [],
    device.id,
    since ?? Infinity,
    now,
  );
  const complete = targets.every((n) => pairs.has(n));
  const controls = boxControls(device.last_status);
  const previous = compartments.flatMap((n) => controls[n]?.lidCycle ?? []);
  function advance() {
    if (!complete || !connected) return;
    const next = [...scans, pairs];
    setSince(null);
    setScans(next);
    if (next.length === 3) {
      const cycles = targets.map((compartment) => ({
        compartment,
        closed: next[0]!.get(compartment)!,
        open: next[1]!.get(compartment)!,
        returned: next[2]!.get(compartment)!,
      }));
      setResults([...accepted, ...cycles].sort((a, b) => a.compartment - b.compartment));
    }
  }
  function summary(cycles: LidCycle[], saved = false) {
    return (
      <div className="space-y-2">
        <p className="text-xs text-muted-foreground">
          {t("lidColumns")} · {t("weightGrams")}
        </p>
        {cycles.map((c) => {
          const pass = passes(c);
          const delta = c.returned.last - c.closed.last;
          const Icon = pass ? CheckCircle2 : TriangleAlert;
          const stored = controls[c.compartment]?.lidCycle;
          return (
            <div key={c.compartment} className="rounded-xl border p-2.5 text-sm tabular-nums">
              <div className="flex items-center justify-between gap-2 font-semibold">
                <span>
                  #{c.compartment} · Δ {delta > 0 ? "+" : ""}
                  {grams(delta)}
                </span>
                <span className={pass ? "text-green-700" : "text-destructive"}>
                  <Icon className="mr-1 inline size-4" aria-hidden />
                  {t(pass ? "lidPass" : "lidRecheck")}
                </span>
              </div>
              <p>
                {grams(c.closed.last)} → {grams(c.open.last)} → {grams(c.returned.last)}
              </p>
              {saved && stored && (
                <p className="text-xs text-muted-foreground">
                  {new Date(stored.savedAt).toLocaleString()}
                </p>
              )}
            </div>
          );
        })}
      </div>
    );
  }
  return (
    <Dialog
      open
      onOpenChange={(open) => {
        if (!open && !mutation.isPending) close();
      }}
    >
      <DialogContent>
        <DialogHeader>
          <DialogTitle>{t("lidTitle")}</DialogTitle>
          <DialogDescription>
            {device.name} · {t("lidScope")}
          </DialogDescription>
        </DialogHeader>
        {review ? (
          <>
            <p role="status" className="font-semibold">
              {t(mutation.isSuccess ? "lidSaved" : "lidPassed")} {accepted.length}/6
            </p>
            {summary(results)}
            <p className="text-sm text-muted-foreground">{t("lidRule")}</p>
            {mutation.isError && (
              <p role="alert" className="text-destructive">
                {t("lidSaveError")}
              </p>
            )}
            {mutation.isSuccess ? (
              <Button
                onClick={() => {
                  close();
                  onRefill();
                }}
              >
                {t("boxSetupRefill")}
              </Button>
            ) : (
              <>
                {retry.length > 0 && (
                  <Button
                    variant="outline"
                    disabled={mutation.isPending}
                    onClick={() => {
                      mutation.reset();
                      setTargets(retry);
                      setScans([]);
                      setResults(accepted);
                    }}
                  >
                    {t("lidRetry")} {retry.map((n) => "#" + n).join(", ")}
                  </Button>
                )}
                <Button
                  disabled={!accepted.length || mutation.isPending}
                  onClick={() => mutation.mutate()}
                >
                  {t(mutation.isPending ? "loading" : "lidSave")}
                </Button>
              </>
            )}
          </>
        ) : (
          <>
            <div className="flex gap-1" aria-hidden>
              {steps.map((key, i) => (
                <span
                  key={key}
                  className={`h-1.5 flex-1 rounded-full ${i <= step ? "bg-primary" : "bg-muted"}`}
                />
              ))}
            </div>
            <p className="text-sm font-semibold">
              {step + 1}/3 · {t("compartment")} {targets.join(", ")}
            </p>
            <p>{t(steps[step]!)}</p>
            {!connected && (
              <p role="alert" className="text-destructive">
                {t("lidOffline")}
              </p>
            )}
            {measuring ? (
              <>
                <p role="status" className="text-sm">
                  {t("lidWait")} · {Math.floor((now - since) / 1000)} {t("lidSeconds")}
                </p>
                <div className="grid grid-cols-2 gap-2">
                  {targets.map((n) => {
                    const pair = pairs.get(n);
                    const value = latest.get(n);
                    return (
                      <div key={n} className="rounded-xl bg-muted p-3 text-sm tabular-nums">
                        <b>#{n}</b> · {value ? grams(value.weight) + " " + t("weightGrams") : "—"}
                        <p className="text-xs">
                          {pair
                            ? t(stable(pair) ? "lidStable" : "lidUnstable")
                            : value
                              ? "1/2"
                              : "0/2"}
                        </p>
                      </div>
                    );
                  })}
                </div>
                <Button disabled={!connected || !complete} onClick={advance}>
                  {t(step === 2 ? "lidReview" : "lidNext")}
                </Button>
                <Button variant="outline" onClick={() => setSince(null)}>
                  {t("lidRescan")}
                </Button>
              </>
            ) : (
              <>
                <Button
                  disabled={!connected}
                  onClick={() => {
                    const start = Date.now();
                    setNow(start);
                    setSince(start);
                  }}
                >
                  {t(actions[step]!)}
                </Button>
                {step === 0 && previous.length > 0 && (
                  <details>
                    <summary className="cursor-pointer text-sm font-semibold">
                      {t("lidPrevious")}
                    </summary>
                    {summary(previous, true)}
                  </details>
                )}
              </>
            )}
          </>
        )}
        <Button variant="ghost" disabled={mutation.isPending} onClick={close}>
          {t(mutation.isSuccess ? "lidDone" : "cancel")}
        </Button>
      </DialogContent>
    </Dialog>
  );
}
