import io

# crates.io yanked serde 1.0.229; relax the exact pin to a caret requirement
# so cargo can pick any published 1.0.x.
p = "Cargo.toml"
t = io.open(p, encoding="utf-8").read()
t = t.replace('"=1.0.229"', '"1.0.229"')
t = t.replace('"=1.0.151"', '"1.0.151"')
io.open(p, "w", encoding="utf-8", newline="").write(t)
print("wallet-engine serde pin relaxed")
