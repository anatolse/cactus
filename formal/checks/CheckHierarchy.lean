def main : IO UInt32 := do
  let probe ← IO.Process.spawn { cmd := "lean", args := #["--run", "checks/CheckOrders.lean", "hierarchy"] }
  probe.wait
