PSP MINIMAL - АВАРИЙНЫЙ НАБОР (TZ, раздел 5)

Эта папка лежит на карте памяти: ms0:/RECOVERY/
Она нужна, если PSP не загружается как обычно.

ЧТО ВНУТРИ
- README.txt          этот файл
- config.cfg          копия рабочих настроек PSP Minimal (ms0:/PSPMINIMAL/config.cfg)
- PLUGINS.TXT         копия списка плагинов (ms0:/SEPLUGINS/PLUGINS.TXT)

БЫСТРОЕ ВОССТАНОВЛЕНИЕ
1. Выключите PSP. Зажмите SELECT и включите PSP: ARK пропускает свои
   настройки и запускает XMB. Панель PSP Minimal тогда не загружается.
2. Если панель упала 3 раза подряд, она сама показывает экран
   "РЕЖИМ ВОССТАНОВЛЕНИЯ". Там можно сбросить настройки,
   выйти в меню Sony или выключить PSP.
3. Чтобы сбросить настройки вручную с ПК:
   - замените ms0:/PSPMINIMAL/config.cfg на config.cfg из этой папки;
   - удалите ms0:/PSPMINIMAL/boot.cnt;
   - верните ms0:/SEPLUGINS/PLUGINS.TXT из этой папки;
   - удалите ms0:/SEPMINIMAL-плагин: переименуйте
     ms0:/SEPLUGINS/pspmin_menu.prx в pspmin_menu.prx.off (или удалите).
4. DC10 (входит в FasterARK_psp_full.zip): положите папку DC10 в
   ms0:/PSP/GAME/ и запустите из Recovery Menu (кнопка HOME при загрузке
   с зажатой кнопкой) или через Custom Launcher.
5. Полный сервисный режим для PSP-3000: Baryon Sweeper через ПК
   (см. docs/RECOVERY.md). ПЕРЕД ПЕРВЫМ РЕЛИЗОМ проверить маршрут
   на PSP-3008.

ВАЖНО
- PSP Minimal никогда не пишет в flash0/flash1.
- Прошивка ставится через FasterARK, постоянная - через CustomIPL.
- Тема подключается через CXMB только с карты памяти.
