# Native drawing: первый срез

Необязательная C++23 библиотека `portals::drawing` содержит владеющие шрифтовые ресурсы и неизменяемый список команд для измеренного UTF-8 текста, линий и прямоугольников. Результат записывается прямо в RGB24 буфер существующего RasterContext, без промежуточного PNG. Используются встроенные проверенные Noto Serif Regular, Noto Sans Regular и Noto Sans Mono Regular под SIL OFL1.1. Выбор: `Font::builtinSerif`, `Font::builtinSans`, `Font::builtinMono`. Отсутствующий глиф возвращает `UNSUPPORTED_GLYPH`, без подмены шрифта; шрифты из документов или произвольных файлов этот API не принимает.

Команды и текст получают фиксированную ёмкость после admission SourceBudget. Font/Scene сохраняют кредиты до последнего владельца. Временные glyph allocations учитываются на том же корне и ограничены отдельным пределом. Для общего бюджета RasterContext надо создавать на том же SourceBudget. Отмена кооперативная между глифами и строками растра. Пределы не являются измерением всего RSS.

STB truetype зафиксирован на commit6b5799bae8a1fe3792691ef4b72ae26434c3e799; локальная правка проверяет отказ allocation scanline до арифметики указателей. Вендорные assertions отключены только в implementation TU; OOM/denial переводится в ошибку всего результата, частичный bitmap не публикуется. Сложный shaping и полный TeX не входят в этот срез.

Сборка компонента: `cmake -S libs/drawing -B BUILD -DPortals_DIR=SDK/lib/cmake/Portals -DPORTALS_DRAWING_BUILD_TESTS=ON`. Цели `portals_drawing_tests` и `portals_drawing_allocation_tests`; проверка `ctest --test-dir BUILD -R portals.drawing --output-on-failure`. `PORTALS_DRAWING_ENABLE=OFF` исключает implementation/fonts/tests до обработки ресурсов. Tests не открывают окна и не запускают дочерние процессы.

Установленный компонент доступен через `find_package(PortalsDrawing CONFIG REQUIRED)` и `portals::drawing`; маленький внешний consumer находится в `tests/consumer`. Базовые RasterContext/SourceBudget берутся из published `portals::core`, а не дублируются. Лицензии и происхождение assets сохраняются в пакете.
