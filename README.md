# Nandi - Бортовой компьютер на ESP32

Проект умного бортового компьютера для мотоцикла/скутера (например, Yamaha FZ) на базе контроллера **ESP32**, включающий в себя:
*   Автоматическое управление реле зажигания при подключении сопряженного iPhone по Bluetooth (с защитой от изменения MAC-адресов через привязку IRK).
*   Отображение скорости, времени, температуры, влажности и трех одометров (суточный, общий, сервисный) на OLED дисплее SSD1306.
*   Сохранение пробегов в энергонезависимую память.
*   Обновление прошивки по воздуху (Cloud OTA Update) через удобную веб-панель администрирования.

---

## Схема подключения компонентов (Mermaid)

Ниже представлена интерактивная графическая схема распиновки. При просмотре репозитория на GitHub она автоматически отображается как визуальный граф.

```mermaid
graph TD
    %% Элементы схемы
    subgraph ESP32 [Плата ESP32]
        3V3[3.3V]
        GND[GND]
        G0[GPIO 0 - BOOT / Сброс]
        G4[GPIO 4 - Реле зажигания]
        G16[GPIO 16 - RX2 / GPS TX]
        G17[GPIO 17 - TX2 / GPS RX]
        G25[GPIO 25 - SDA / Дисплей]
        G26[GPIO 26 - SCL / Дисплей]
        G33[GPIO 33 - Data / DHT11]
    end

    subgraph Display [OLED Дисплей SSD1306]
        D_VCC[VCC]
        D_GND[GND]
        SDA[SDA]
        SCL[SCL]
    end

    subgraph GPS [GPS Модуль Neo-6M]
        G_VCC[VCC]
        G_GND[GND]
        TX[TX]
        RX[RX]
    end

    subgraph DHT [Датчик DHT11]
        T_VCC[VCC]
        T_GND[GND]
        OUT[OUT / DATA]
    end

    subgraph Relay [Модуль Реле]
        R_VCC[VCC]
        R_GND[GND]
        IN[IN / S]
    end

    %% Подключения питания
    3V3 --> D_VCC
    3V3 --> G_VCC
    3V3 --> T_VCC
    3V3 --> R_VCC

    GND --> D_GND
    GND --> G_GND
    GND --> T_GND
    GND --> R_GND

    %% Сигнальные подключения
    G4 --> IN
    G16 --> TX
    G17 --> RX
    G25 --> SDA
    G26 --> SCL
    G33 --> OUT

    %% Сброс
    GND -.->|Кнопка Сброса| G0

    style ESP32 fill:#2d3748,stroke:#333,stroke-width:2px;
    style Display fill:#1a202c,stroke:#2196f3,stroke-width:1px;
    style GPS fill:#1a202c,stroke:#4caf50,stroke-width:1px;
    style DHT fill:#1a202c,stroke:#ff9800,stroke-width:1px;
    style Relay fill:#1a202c,stroke:#f44336,stroke-width:1px;
```

---

## Таблица распиновки (Pinout Reference)

| Компонент | Вывод компонента | Пин на ESP32 | Описание / Назначение |
| :--- | :---: | :---: | :--- |
| **Реле** | IN / Signal | **GPIO 4** | Управление зажиганием (Активный HIGH) |
| **Кнопка BOOT** | Кнопка / Земля | **GPIO 0** | Удержание при включении для сброса Bluetooth-владельца |
| **OLED Дисплей** | SDA | **GPIO 25** | Передача данных I2C |
| **OLED Дисплей** | SCL | **GPIO 26** | Тактирование I2C |
| **Датчик DHT11** | OUT / DATA | **GPIO 33** | Чтение показаний температуры и влажности |
| **GPS Модуль** | TX | **GPIO 16** | Прием данных от GPS по UART2 |
| **GPS Модуль** | RX | **GPIO 17** | Передача команд в GPS по UART2 |
| **Питание** | VCC | **3.3V / VIN** | Питание всех периферийных модулей (3.3V) |
| **Земля** | GND | **GND** | Общая земля схемы |

---

## Ссылка для OTA-обновления прошивки

Прямая ссылка на скомпилированный файл прошивки для вставки в админ-панель бортового компьютера:

`https://raw.githubusercontent.com/ok-n-roll/nandi/main/build/Nandi.ino.bin`
