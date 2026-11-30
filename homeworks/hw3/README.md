# HW3. Семантический анализ Funny

Нужны `make`, `gcc` или `clang` и соседние папки `hw1`, `hw2`. Для тестов нужен Python 3.

```sh
make
./hw3 example.funny
./hw3 --verbose example.funny  # дерево с позициями и номерами узлов
make test
make check  # те же тесты под ASan/UBSan
```

- Поддерживаются функции и формулы, `int` и `int[]`, локальные с аннотацией и с выводом типа, массивы, вызовы с несколькими результатами, условия, циклы, контракты, кванторы, `assert` и `assume`.
- Типы, ограничения, формат дерева и подключение к HW4 — [types.md](types.md). Заголовок API — [include/hw3.h](include/hw3.h).
- Тесты — [положительные](tests/positive), [отрицательные](tests/negative), [C API](tests/unit.c) и [ожидания для примеров курса](tests/examples.expected). Запуск примеров — [tests/run.py](tests/run.py).
