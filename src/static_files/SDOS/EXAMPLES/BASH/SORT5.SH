#!/bin/bash
# Sort 5 random numbers upwards.
numbers=()
for i in 1 2 3 4 5; do numbers+=($((RANDOM % 1000))); done
echo "before: ${numbers[*]}"
for ((i = 0; i < 5; i++)); do
  for ((j = 0; j < 4 - i; j++)); do
    if ((numbers[j] > numbers[j + 1])); then
      t=${numbers[j]}; numbers[j]=${numbers[j + 1]}; numbers[j + 1]=$t
    fi
  done
done
echo "after:  ${numbers[*]}"
ok=yes
for ((i = 0; i < 4; i++)); do ((numbers[i] <= numbers[i + 1])) || ok=no; done
echo "sorted: $ok"
