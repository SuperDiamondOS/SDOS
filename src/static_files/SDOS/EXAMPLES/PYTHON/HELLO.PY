# SDOS Python: no modules or external runtime needed.
print("Hello from SDOS Python!")

def square(number):
    return number * number

values = []
for number in range(1, 6):
    values.append(square(number))

print("Squares:", values)
total = 0
for value in values:
    total += value
print("Total:", total)

if total == 55:
    print("PYTHON TEST PASS")
else:
    print("PYTHON TEST FAILED")
