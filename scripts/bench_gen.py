#!/usr/bin/env python3
"""Generate a large, valid data/ folder for the scale benchmarks.

    python3 scripts/bench_gen.py OUTDIR [--customers 1000] [--cars 500]
                                       [--reservations 10000] [--audit 5000]

Writes users.csv, cars.csv, reservations.csv and audit_log.csv in the
exact formats the
program saves (docs/DATA_FORMATS.md). Reservations never overlap on a
car, so the loader keeps every row; dates start tomorrow, so the
fleet-wide /pickups endpoint has real work to do. Passwords are not
derivable from the placeholder hashes - the files exist for load and
REST measurements only.
"""
import argparse
import datetime
import os
import random


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("outdir")
    parser.add_argument("--customers", type=int, default=1000)
    parser.add_argument("--cars", type=int, default=500)
    parser.add_argument("--reservations", type=int, default=10000)
    parser.add_argument("--audit", type=int, default=5000)
    parser.add_argument("--seed", type=int, default=12345)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    os.makedirs(args.outdir, exist_ok=True)

    placeholder = "pbkdf2_sha256$600000$" + "0" * 64
    with open(os.path.join(args.outdir, "users.csv"), "w", newline="\n") as f:
        f.write("username,salt,hash,role,blocked,failedLogins,balance,loyaltyPoints,"
                "lifetimePoints,completedRentals,licenseExpiry\n")
        f.write(f"admin,{'a' * 32},{placeholder},Manager,0,0,0,0,0,0,\n")
        for i in range(args.customers):
            points = rng.randint(0, 3000)
            f.write(f"customer{i:05d},{rng.getrandbits(128):032x},{placeholder},Customer,0,0,"
                    f"{rng.randint(0, 50000) / 100:.2f},{points},{points},{rng.randint(0, 40)},\n")

    brands = ["Saipa", "Peugeot", "IKCO", "Hyundai", "Mercedes", "Kia", "Toyota"]
    with open(os.path.join(args.outdir, "cars.csv"), "w", newline="\n") as f:
        f.write("name,brand,pricePerDay,status,income,maintenanceCost,odometerKm,"
                "serviceIntervalKm,lastServiceKm\n")
        for i in range(args.cars):
            odometer = rng.randint(0, 120000)
            f.write(f"Car {i:04d},{rng.choice(brands)},{rng.randint(25, 220)},0,"
                    f"{rng.randint(0, 900000) / 100:.2f},{rng.randint(0, 90000) / 100:.2f},"
                    f"{odometer},10000,{max(0, odometer - rng.randint(0, 12000))}\n")

    start = datetime.date.today() + datetime.timedelta(days=1)
    per_car = [0] * args.cars  # next free day offset per car
    with open(os.path.join(args.outdir, "reservations.csv"), "w", newline="\n") as f:
        f.write("id,carName,customer,requestTime,startDate,endDate,seriesId\n")
        for rid in range(1, args.reservations + 1):
            car = rng.randrange(args.cars)
            first = per_car[car] + rng.randint(0, 3)
            length = rng.randint(1, 6)
            per_car[car] = first + length  # strictly after this booking
            s = start + datetime.timedelta(days=first)
            e = s + datetime.timedelta(days=length - 1)
            f.write(f"{rid},Car {car:04d},customer{rng.randrange(args.customers):05d},{rid},"
                    f"{s.isoformat()},{e.isoformat()},0\n")
    # A realistic audit trail, so /audit?limit=500 measures real work.
    actions = ["login.ok", "reservation.made", "car.delivered", "car.returned",
               "loyalty.earned", "maintenance.logged"]
    with open(os.path.join(args.outdir, "audit_log.csv"), "w", newline="\n") as f:
        f.write("date,actor,action,result,detail\n")
        for i in range(args.audit):
            f.write(f"{start.isoformat()},customer{rng.randrange(args.customers):05d},"
                    f"{rng.choice(actions)},ok,Car {rng.randrange(args.cars):04d} entry {i}\n")
    print(f"wrote {args.customers + 1} users, {args.cars} cars, "
          f"{args.reservations} reservations, {args.audit} audit entries to {args.outdir}")


if __name__ == "__main__":
    main()
