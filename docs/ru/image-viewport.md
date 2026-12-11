# Просмотр большого изображения {#image-viewport-ru}

[English version](../image-viewport.md)

ImageViewport показывает ограниченный owning-crop логического изображения. SDK
вычисляет fit-page, fit-width, actual-size, процентный zoom и pan по двум осям.
Прикладной провайдер поставляет метаданные и готовый RGB-tile на worker. Размеры
логического оригинала могут превышать resident-лимиты RasterImage.

## Подключение источника

Создайте ImageViewportSource в UI-потоке сцены: передайте провайдер, существующий
общий SourceBudget и домен RasterContext, используемый native raster paint. Host
заранее подключает background executor и mixed raster setup из разделов
[растровых ресурсов](raster-resources.md) и [Application](application.md).

\snippet guide_image_viewport.cpp image-viewport-mount

Полный [безоконный клиент](../examples/guide_image_viewport.cpp) генерирует
виртуальное изображение 12000×18000, выделяя только выходной tile 240×160.
Соберите и запустите цель portals_docs_image_viewport с PORTALS_BUILD_TESTS=ON.
Она не открывает терминал, файлы и сеть.

ImageViewportConfig задаёт начальные mode/zoom/pan, шаг стрелок/колеса, шаг zoom
и возможность drag. Ведущий > показывает фокус; Tab и Shift+Tab используют
обычный router сцены. Стрелки и колесо двигают на шаг в графических единицах ячеек.
PgUp/PgDn прокручивают viewport. Home/End переходят к границам изображения.
Ctrl+Up/Down меняют zoom. Левая кнопка перетаскивает изображение, если host
поддерживает pointer capture/motion. Эти действия не меняют номер страницы книги.

Между кадрами вызывайте setImageViewportMode, setImageViewportZoom,
setImageViewportPan и panImageViewport. setImageViewportAnchor восстанавливает
нормализованный центр в координатах оригинала. imageViewportStatus различает
запрошенные настройки и committed clamped pan/scale/crop и сообщает признаки
границ. Явный zoom ограничивается включительным диапазоном источника:
по умолчанию 25…800 процентов.

Новый источник начинается сверху слева. Resize, mode и zoom сохраняют committed
нормализованный центр оригинала, затем ограничивают pan новыми границами.
Целые размеры округляются вверх; pan из якоря — до ближайшего пикселя.
Пустой viewport не запускает работу провайдера.

## Провайдер и владение

Реализуйте ImageViewportProvider::metadata(requestedRevision,stop) и sample.
Оба метода обслуживают точную положительную ревизию, запрошенную UI, либо
возвращают REVISION_CHANGED. Провайдер проверяет реальные изменения backing
файла/контента: скопированного номера ревизии поверх нестабильных байтов
недостаточно. Источник повторно проверяет metadata после sampling и сравнивает
ревизию с размерами оригинала.

\snippet guide_image_viewport.cpp image-viewport-provider

Запрос sampling содержит полный scaled extent и полуоткрытый crop в этом
scaled изображении. Верните ровно crop.width×crop.height пикселей. Owning image
должен иметь настоящий общий budget root и raster domain, переданные при создании
источника. Чужой root/domain, неверный extent и ревизия отклоняются.

Резервируйте provider-owned и транзитивно удерживаемые full RGB owners, caches,
work buffers и tiles в том же root до выделения памяти. Невыходящий из codec call
opaque internal scratch может подчиняться отдельно описанным codec limits;
root credits его не учитывают и не гарантируют RSS. Удерживаемые RGB owners
под это исключение не подпадают. Сохраняйте кредит до освобождения настоящего owner, даже если видна только
обрезка. Резервы source/control/work/frame SDK, старые и ожидающие tiles используют
тот же root. Счётчики обозначают ёмкости резервов и консервативные metadata allowances,
а не RSS процесса. Cancellable permit сериализует callbacks одного источника,
не удерживая его mutex во время прикладного кода. Same-thread reentry возвращает
WOULD_BLOCK до admission; совместное использование provider несколькими sources
требует прикладной синхронизации. Отмена не прерывает принудительно blocking codec.

## Замена и ограничения

Другая логическая страница требует новой identity источника, даже если обе
страницы имеют content revision 1. setImageViewportSource принимает замену на
прежнем budget root. Commit проверяет resource, точную revision, UI generation,
viewport и captured raster metrics. Ошибка intent той же страницы сохраняет
последнего корректного owner. Прежняя перегрузка использует
`ImageViewportFrameRetention::DISCARD`: память может оставаться зарезервированной,
но пиксели другого источника скрыты. Явная перегрузка `PRESERVE` может показывать
предыдущий владеющий кадр при подготовке или ошибке замены, пока совпадают viewport,
растровая геометрия и домен ресурсов. Status различает запрошенную и committed
identity. Anchor принадлежит committed странице: его нельзя сохранять как закладку
запрошенной страницы. При смене книги используйте `DISCARD`; следующий `PRESERVE`
не вернёт отброшенную страницу до commit нового кадра. Политика не обещает
атомарного показа кадра самим терминалом.

По умолчанию один resident tile сохраняет границы frame: 1920×1080,
2073600 пикселей и 8 MiB. Логические метаданные оригинала имеют отдельный
конфигурируемый лимит 2^36 пикселей. Слишком большой видимый crop возвращает
PAGE_TOO_LARGE без частичного viewport и скрытого увеличения caps. Первый control
использует один owning visible tile; новый multi-tile compositor, parser, codec,
renderer, writer и worker pool не добавляются.

Ошибки подготовки доступны в status и managed error observer. Polling-цикла
ошибок/capacity нет: retryImageViewport явно повторяет попытку, новый корректный
intent также может начать подготовку. Hide/remove отменяют scoped waiter без join
workers. Paint выводит только clipped Canvas::image committed immutable tile,
без metadata, decode, resample, I/O и ожидания worker.

