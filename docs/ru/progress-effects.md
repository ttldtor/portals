# Процедурные индикаторы прогресса

`ProgressEffect` владеет подготовленной картинкой. Вы можете добавить поверхность
через `ui::progressEffect` в существующее приложение и передавать её окончательный
viewport, прогресс и номер кадра в `prepareProgressEffect`. Компонент не запускает
часы, таймеры, потоки или работу. Анимацией управляет существующий scheduler
приложения; paint выводит только уже подготовленные одноклеточные глифы.

```cpp
ui::Ref<ProgressEffect> artwork;
auto recipe = ui::progressEffect(artwork).height(2);
// Mount recipe through the existing ManagedScene, then use its final layout viewport.
ProgressEffectState state;
state.progress = {ProgressMode::DETERMINATE, .5};
state.frame = 45;
auto result = prepareProgressEffect(app.tree(), artwork.node(),
                                   ProgressEffectPreset::TOY_SLEIGH, state, viewport);
```

Номер кадра задаёт приложение: один reference tick соответствует 1/30 секунды.
Счётчик беззнаковый; нативная реализация намеренно не повторяет знаковое
переполнение битовых операций JavaScript после двух миллиардов кадров.
`completion` — отдельная конечная фаза успокоения от нуля до единицы.
В determinate/failed/cancelled используется `value`, в indeterminate — `phase`,
при успехе — единица, а hidden очищает картинку. Терминальные состояния и reduced
motion останавливают reference tick. Они не завершают и не отменяют работу приложения.

Подготовка проверяет все доли и политику ресурсов. По умолчанию площадь ограничена
16 384 клетками; нулевой размер даёт пустую презентацию за постоянное время.
Ошибка памяти, неверные данные или повторный вход сохраняют прежний целый кадр.
Подготовку вызывают вне frame дерева и повторяют после resize. Paint проверяет
совпадение подготовленного и окончательного размеров и не выделяет owning storage.
Глифы остаются действительными до завершения содержащего их frame.

Для Toy удобно выделить две строки. При уменьшении отображается вся исходная
плоскость точек; на очень малом размере детали и цвета объединяются. Однострочные
животные сохраняют минимальный размер фигурки и безопасно обрезаются, если места
меньше. Unicode-глиф шириной не в одну клетку заменяется ASCII-символом. Явный
ASCII также поддерживается; braille превращается в символ плотности, поэтому
сохраняются границы, а не идентичность рисунка.

Recipe задаёт style identity: фон и основной текст следуют активной теме без
повторной подготовки данных. Красные, жёлтые, зелёные и синие акценты адаптируются
к яркости фона; в `ProgressEffectOptions` можно задать собственные цвета.
Дополнительной непрозрачной панели у поверхности нет.

Процедурные рисунки адаптированы из закреплённого MIT-исходника cli-kit;
обязательное уведомление поставляется с SDK. Время и владение реализованы
нативным C++-компонентом, без JavaScript runtime.

## Семейство LoadingState

`smooth`, `fade`, `water`, `bricks`, `snake`, `train`, `domino`, `zip`, `mow`, `lights`, `fuse`, `almost`, `pacman`, `classic`, `pong`, `decode`, `fish`, `hearts`, `barcode`, `battery`, `disco`, `bowling`, `popcorn`, `volume`.

У каждого варианта собственное процедурное поведение и реакция на завершение. Поезд повторяет вагоны за пределами исходной backing string, заполняя широкую область полностью. Popcorn использует две ограниченные сортировки на месте вместо квадратичного поиска рангов; детерминированный порядок сохранён.

## Семейство Animal

`bunny`, `worm`, `frog`, `lizard`, `spider`, `ducks`, `snail`, `bat`, `mouse`, `crab`.

## Семейство BloodBar

`pulse`, `drip`, `donor`, `stitch`, `vein`, `vials`.

## Семейство Toy

`jinglebells`, `sleigh`, `toytrain`, `trees`, `candycane`, `snowfall`, `slinky`, `reindeer`, `fidget`, `presents`.

## Нативная галерея

Пример `portals_progress_effect_gallery` собирается при `PORTALS_BUILD_EXAMPLES=ON`.
Он использует обычное managed-приложение, существующий scheduler и одну видимую
подготовленную поверхность. Пример не запускает работу и не обращается к файлам
или сети.

```powershell
.\portals_progress_effect_gallery.exe --theme dark
.\portals_progress_effect_gallery.exe --theme light --mode 46 --progress 0.55
.\portals_progress_effect_gallery.exe --theme dark --mode 46 --reduced-motion
.\portals_progress_effect_gallery.exe --help
```

F3/F4 выбирают предыдущий/следующий эффект; F2 меняет тему. Space приостанавливает
и возобновляет анимацию; F5 переключает работу, успех, ошибку и отмену. F10 завершает
пример. `--ascii` выбирает переносимые глифы, `--seconds N` ограничивает длительность
показа. `--progress` фиксирует значение работы, `--mode` выбирает номер 0–49
в порядке семейств выше. `--check` проверяет подготовку без открытия терминала.
`--help` описывает параметры, значения по умолчанию, ограничения и коды завершения.

### Записанные примеры

| Семейство, 32 колонки | Тёмная тема | Светлая тема |
|---|---|---|
| LoadingState.water | ![Вода, тёмная](../images/progress-effects/water-dark-narrow.gif) | ![Вода, светлая](../images/progress-effects/water-light-narrow.gif) |
| Animal.ducks | ![Утки, тёмная](../images/progress-effects/ducks-dark-narrow.gif) | ![Утки, светлая](../images/progress-effects/ducks-light-narrow.gif) |
| BloodBar.pulse | ![Пульс, тёмная](../images/progress-effects/pulse-dark-narrow.gif) | ![Пульс, светлая](../images/progress-effects/pulse-light-narrow.gif) |
| Toy.slinky | ![Пружина, тёмная](../images/progress-effects/slinky-dark-narrow.gif) | ![Пружина, светлая](../images/progress-effects/slinky-light-narrow.gif) |

Полный каталог: [тёмная тема, 80 колонок](../images/progress-effects/catalog-dark-wide.png),
[светлая тема, 80 колонок](../images/progress-effects/catalog-light-wide.png),
[тёмная тема, 32 колонки](../images/progress-effects/catalog-dark-narrow.png),
[светлая тема, 32 колонки](../images/progress-effects/catalog-light-narrow.png).

Это кадрированные нативные пиксели xterm, воспроизводящего записанный вывод
Windows ConPTY с исходными временными отметками. Это не снимки физического
Windows Terminal; терминальный шрифт может отличаться. GIF сохраняют записанную
скорость: 1,6 секунды, 32 кадра с частотой 20 кадров/с. Листы каталога содержат все
пятьдесят снятых эффектов, а не нарисованные макеты. Сессии проверяют 80×25 и 32×18,
resize, паузу/возобновление и штатный выход. Пауза, конечные состояния и reduced
motion не создают вывода в покое. Минимальные размеры, Unicode/ASCII, смена темы,
ошибки выделения памяти и paint без выделений отдельно проверены нативными тестами.

Пятьдесят пресетов образуют четыре полных семейства сохранённого reference;
остальные семейства cli-kit остаются вне этого API. Это нативная адаптация с явными
контрактами ресурсов и времени, а не обещание совпадения с браузерным рендером.
