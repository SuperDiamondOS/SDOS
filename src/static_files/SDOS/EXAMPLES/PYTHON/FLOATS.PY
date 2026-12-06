print("SDOS Python 64-bit floats")
print("Literals:", [0.5, 1.25, -2.0, 1e3])
print("Division:", 5 / 2)
print("Binary rounding:", 0.1 + 0.2)

def area(radius):
    return 3.141592653589793 * radius * radius

print("Circle area:", area(2.0))
value = 0.0
for i in range(1000):
    value += 0.5

print("Sum:", value)
print("Conversions:", float("1.25"), int(-3.9))
print("Floor / modulo:", -7.5 // 2, -7.5 % 2)
print("Tiny value:", 5e-324)
if value == 500.0 and float("2.5") + 2 == 4.5 and 2 ** -3 == .125:
    print("PYTHON FLOAT TEST PASS")
else:
    print("PYTHON FLOAT TEST FAILED")
