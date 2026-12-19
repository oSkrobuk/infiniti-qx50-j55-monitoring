#include <unity.h>

#include <Arduino.h>
#include <LittleFS.h>

#include "AlertManager.h"
#include "BuzzerStub.h"

// Тесты движка проверок: пороги, подтверждение условия, тайминги, режимы
// повтора, журнал и персистентность.
//
// Каждый тест работает со своим экземпляром AlertManager — конструктор полностью
// сбрасывает состояние, поэтому глобальный alert_manager из прошивки тесты
// не задевают и порядок их выполнения не важен

// Стартовое время. Ненулевое намеренно: антидребезг сравнивает last_trigger_ms_
// с нулем как с признаком «еще ни разу не срабатывало», и при millis() == 0
// первое срабатывание было бы неотличимо от отсутствия срабатываний
static constexpr unsigned long TEST_NOW_MS = 100000;

// Метрики со свежими отметками времени и значениями в пределах нормы:
// ни одна из девяти проверок на них не срабатывает
static CanMetrics fresh_metrics()
{
    CanMetrics m       = {};
    const uint32_t now = millis();

    m.engine_coolant_ts    = now;
    m.engine_oil_ts        = now;
    m.radiator_coolant_ts  = now;
    m.engine_rpm_ts        = now;
    m.turbo_boost_volt_ts  = now;
    m.oil_pressure_volt_ts = now;
    m.battery_voltage_ts   = now;
    m.cvt_temp_ts          = now;

    m.engine_coolant    = 90.0f;
    m.engine_oil        = 90.0f;
    m.radiator_coolant  = 50.0f;
    m.engine_rpm        = 800.0f;
    m.oil_pressure_volt = 2.0f;
    m.battery_voltage   = 13.5f;
    m.cvt_temp          = 70.0f;

    return m;
}

// Те же метрики, но с перегретым маслом ДВС — срабатывает ровно E01.
// Отдельная функция нужна там, где update() вызывается повторно после сдвига
// времени: отметки *_ts должны быть свежими на момент каждого вызова
static CanMetrics fresh_metrics_with_oil_high()
{
    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;
    return m;
}

// Подать метрики так, чтобы нарушенное условие успело подтвердиться: первый
// вызов только запускает отсчет, алерт поднимается на втором — через
// ALERT_CONFIRM_MS_DEF. Кратковременный выброс за диапазон алертом не считается
static void update_confirmed(AlertManager &am, const CanMetrics &m)
{
    am.update(m);
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(m);
}

// Конфиг проверок, где E01 переведена в однократный режим (enabled = false)
static constexpr const char *E01_ONCE_JSON =
    "{\"E01\":{\"enabled\":false,\"param1\":98.0,\"param2\":0.0,\"param3\":0.0}}";

void setUp(void)
{
    mock_fs_reset();
    buzzer_alert_count = 0;
    mock_set_millis(TEST_NOW_MS);
}

void tearDown(void) {}

// ── Базовое поведение ────────────────────────────────────────────────────────

static void test_normal_metrics_do_not_trigger(void)
{
    AlertManager am;
    update_confirmed(am, fresh_metrics());

    TEST_ASSERT_FALSE(am.has_active_alert());
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);
}

static void test_zero_timestamp_skips_check(void)
{
    // Метрика запредельная, но ни одного кадра по ней не приходило —
    // проверять нечего
    CanMetrics m = {};
    m.engine_oil = 200.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_FALSE(am.has_active_alert());
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
}

// ── Подтверждение условия ────────────────────────────────────────────────────

static void test_alert_needs_full_confirm_window(void)
{
    AlertManager am;

    // Первое обнаружение только запускает отсчет
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_FALSE(am.has_active_alert());

    // За миллисекунду до конца окна алерта все еще нет
    mock_advance_millis(ALERT_CONFIRM_MS_DEF - 1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_FALSE(am.has_active_alert());
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);

    // Ровно на границе условие считается подтвержденным
    mock_advance_millis(1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_STRING("E01", am.active_code());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
    TEST_ASSERT_EQUAL_UINT8(1, am.log_count());
}

static void test_brief_spike_does_not_trigger(void)
{
    AlertManager am;

    // Показатель выскочил за порог на 200 мс и вернулся в норму
    am.update(fresh_metrics_with_oil_high());
    mock_advance_millis(200);
    am.update(fresh_metrics());

    // Дальше все в пределах нормы — ни алерта, ни записи в журнале
    mock_advance_millis(ALERT_CONFIRM_MS_DEF * 2);
    am.update(fresh_metrics());

    TEST_ASSERT_FALSE(am.has_active_alert());
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);
}

static void test_confirm_window_restarts_after_recovery(void)
{
    AlertManager am;

    // Почти дотянули до подтверждения, но показатель вернулся в норму
    am.update(fresh_metrics_with_oil_high());
    mock_advance_millis(ALERT_CONFIRM_MS_DEF - 1);
    am.update(fresh_metrics());

    // Снова вышли за порог — секунду придется отсчитывать заново
    am.update(fresh_metrics_with_oil_high());
    mock_advance_millis(ALERT_CONFIRM_MS_DEF - 1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);

    mock_advance_millis(1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
}

static void test_missing_data_restarts_confirm_window(void)
{
    // Пока по метрике нет кадров, отсчет подтверждения не идет: вернувшееся
    // запредельное значение снова должно продержаться полную секунду
    CanMetrics bad = fresh_metrics_with_oil_high();

    AlertManager am;
    am.update(bad);

    CanMetrics silent    = bad;
    silent.engine_oil_ts = 0; // кадров по температуре масла больше не приходит
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(silent);
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);

    am.update(bad);
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);

    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(bad);
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
}

// ── Тайминги из конфига ──────────────────────────────────────────────────────

static void test_timing_defaults(void)
{
    AlertManager am;

    TEST_ASSERT_EQUAL_UINT32(1000, am.confirm_ms());
    TEST_ASSERT_EQUAL_UINT32(15000, am.retrigger_ms());

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, am.checks_to_json()));
    TEST_ASSERT_EQUAL_UINT32(1000, doc["timing"]["confirm_ms"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(15000, doc["timing"]["retrigger_ms"].as<uint32_t>());
}

static void test_custom_confirm_delays_alert(void)
{
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json("{\"timing\":{\"confirm_ms\":3000}}"));
    TEST_ASSERT_EQUAL_UINT32(3000, am.confirm_ms());

    am.update(fresh_metrics_with_oil_high());

    // Заводской секунды теперь мало
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);

    mock_advance_millis(2000);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
}

static void test_zero_confirm_triggers_immediately(void)
{
    // Ноль отключает подтверждение — поведение до появления тайминга
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json("{\"timing\":{\"confirm_ms\":0}}"));

    am.update(fresh_metrics_with_oil_high());

    TEST_ASSERT_EQUAL_STRING("E01", am.active_code());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
}

static void test_custom_retrigger_interval(void)
{
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json("{\"timing\":{\"retrigger_ms\":5000}}"));
    TEST_ASSERT_EQUAL_UINT32(5000, am.retrigger_ms());

    update_confirmed(am, fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    mock_advance_millis(4999);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    mock_advance_millis(1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(2, buzzer_alert_count);
}

static void test_timing_values_are_clamped(void)
{
    // Из Web UI может прийти что угодно — значения зажимаются в границы
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json(
        "{\"timing\":{\"confirm_ms\":999999,\"retrigger_ms\":10}}"));

    TEST_ASSERT_EQUAL_UINT32(ALERT_CONFIRM_MS_MAX, am.confirm_ms());
    TEST_ASSERT_EQUAL_UINT32(ALERT_RETRIGGER_MS_MIN, am.retrigger_ms());
}

static void test_timing_ignores_garbage(void)
{
    // Нечисловое значение не должно обнулять тайминг
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json(
        "{\"timing\":{\"confirm_ms\":\"быстро\",\"retrigger_ms\":20000}}"));

    TEST_ASSERT_EQUAL_UINT32(ALERT_CONFIRM_MS_DEF, am.confirm_ms());
    TEST_ASSERT_EQUAL_UINT32(20000, am.retrigger_ms());
}

static void test_timing_is_persisted(void)
{
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json(
        "{\"timing\":{\"confirm_ms\":2500,\"retrigger_ms\":30000}}"));

    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("2500") != std::string::npos);
    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("30000") != std::string::npos);
}

static void test_init_loads_timing_from_file(void)
{
    mock_fs_files[CHECKS_CONFIG_FILE] =
        "{\"timing\":{\"confirm_ms\":2000,\"retrigger_ms\":45000},"
        "\"E01\":{\"enabled\":true,\"param1\":98.0,\"param2\":0.0,\"param3\":0.0}}";

    AlertManager am;
    am.init();

    TEST_ASSERT_EQUAL_UINT32(2000, am.confirm_ms());
    TEST_ASSERT_EQUAL_UINT32(45000, am.retrigger_ms());
}

static void test_init_backfills_missing_timing(void)
{
    // Файл от прошивки без таймингов: секция дописывается заводскими значениями
    mock_fs_files[CHECKS_CONFIG_FILE] =
        "{\"E01\":{\"enabled\":true,\"param1\":98.0,\"param2\":0.0,\"param3\":0.0}}";

    AlertManager am;
    am.init();

    TEST_ASSERT_EQUAL_UINT32(ALERT_CONFIRM_MS_DEF, am.confirm_ms());
    TEST_ASSERT_EQUAL_UINT32(ALERT_RETRIGGER_MS_DEF, am.retrigger_ms());
    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("confirm_ms") != std::string::npos);
    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("retrigger_ms") != std::string::npos);
}

// ── Пороги отдельных проверок ────────────────────────────────────────────────

static void test_engine_oil_high_triggers_e01(void)
{
    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_TRUE(am.has_active_alert());
    TEST_ASSERT_EQUAL_STRING("E01", am.active_code());
    TEST_ASSERT_EQUAL_UINT8(1, am.log_count());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
}

static void test_threshold_is_strict(void)
{
    // Порог E01 — 98.0, сравнение строгое: ровно на пороге тревоги нет
    CanMetrics m = fresh_metrics();
    m.engine_oil = 98.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_FALSE(am.has_active_alert());
}

static void test_engine_coolant_high_triggers_e02(void)
{
    CanMetrics m     = fresh_metrics();
    m.engine_coolant = 97.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E02", am.active_code());
}

static void test_radiator_high_triggers_e03(void)
{
    CanMetrics m       = fresh_metrics();
    m.radiator_coolant = 91.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E03", am.active_code());
}

static void test_cvt_high_triggers_e04(void)
{
    CanMetrics m = fresh_metrics();
    m.cvt_temp   = 101.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E04", am.active_code());
}

static void test_rpm_overspeed_triggers_e05(void)
{
    CanMetrics m = fresh_metrics();
    m.engine_rpm = 6600.0f;
    // На высоких оборотах порог давления масла другой — поднимаем напряжение,
    // иначе заодно сработает E08 и перебьет активный код
    m.oil_pressure_volt = 3.5f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E05", am.active_code());
}

static void test_battery_low_triggers_e06(void)
{
    CanMetrics m      = fresh_metrics();
    m.battery_voltage = 11.0f;

    AlertManager am;
    update_confirmed(am, m);
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(m);

    TEST_ASSERT_EQUAL_STRING("E06", am.active_code());
}

static void test_battery_high_triggers_e07(void)
{
    CanMetrics m      = fresh_metrics();
    m.battery_voltage = 15.5f;

    AlertManager am;
    update_confirmed(am, m);
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(m);

    TEST_ASSERT_EQUAL_STRING("E07", am.active_code());
}

static void test_battery_check_waits_for_one_second_above_500_rpm(void)
{
    CanMetrics m = fresh_metrics();
    m.battery_voltage = 11.0f;
    AlertManager am;

    m.engine_rpm = 499.0f;
    am.update(m);
    mock_advance_millis(800);
    m.engine_rpm = 800.0f;
    am.update(m);
    mock_advance_millis(800);
    am.update(m);
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());

    m.engine_rpm = 499.0f;
    am.update(m);
    mock_advance_millis(200);
    m.engine_rpm = 500.0f;
    am.update(m);
    mock_advance_millis(1000);
    am.update(m);
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(m);
    TEST_ASSERT_EQUAL_STRING("E06", am.active_code());
}

// ── E08: порог давления масла зависит от оборотов ────────────────────────────

static void test_oil_pressure_shutdown_and_restart(void)
{
    AlertManager am;
    CanMetrics m = fresh_metrics();
    am.update(m, 1000);
    mock_advance_millis(1000);
    m = fresh_metrics();
    m.oil_pressure_volt = 0.74f;
    am.update(m, 1000);
    TEST_ASSERT_TRUE(am.engine_ready(m.engine_rpm));

    // Остановка во время подтверждения E08, затем остаются 200 об/мин
    for (int i = 0; i < 10; ++i) {
        mock_advance_millis(200);
        m.engine_rpm = 200.0f;
        m.engine_rpm_ts = m.oil_pressure_volt_ts = millis();
        am.update(m, 1000);
        TEST_ASSERT_FALSE(am.engine_ready(m.engine_rpm));
    }
    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);
    TEST_ASSERT_EQUAL_UINT32(0, am.event_next_index());
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());

    // После запуска заново ждем секунду оборотов, потом подтверждение давления
    m.engine_rpm = 500.0f;
    for (int i = 0; i <= 10; ++i) {
        mock_advance_millis(200);
        m.engine_rpm_ts = m.oil_pressure_volt_ts = millis();
        am.update(m, 1000);
        TEST_ASSERT_EQUAL(i >= 5, am.engine_ready(m.engine_rpm));
        TEST_ASSERT_EQUAL_UINT32(i == 10 ? 1 : 0, buzzer_alert_count);
    }
    TEST_ASSERT_EQUAL_STRING("E08", am.active_code());
}

static void test_oil_pressure_stale_rpm_resets_wait(void)
{
    AlertManager am;
    CanMetrics m = fresh_metrics();
    m.oil_pressure_volt = 0.74f;
    am.update(m, 1000);
    mock_advance_millis(1000);
    m.oil_pressure_volt_ts = millis();
    am.update(m, 1000);
    TEST_ASSERT_TRUE(am.engine_ready(m.engine_rpm));
    mock_advance_millis(200);
    am.update(m, 1000);
    TEST_ASSERT_FALSE(am.engine_ready(m.engine_rpm));
    mock_advance_millis(1000);
    m.engine_rpm_ts = m.oil_pressure_volt_ts = millis();
    am.update(m, 1000);
    TEST_ASSERT_FALSE(am.engine_ready(m.engine_rpm));
    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
}

static void test_oil_pressure_low_below_rpm_threshold(void)
{
    // Ниже 3000 об/мин минимум — 1.4 В
    CanMetrics m        = fresh_metrics();
    m.engine_rpm        = 2000.0f;
    m.oil_pressure_volt = 1.3f;

    AlertManager am;
    am.update(m);
    mock_advance_millis(1000);
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E08", am.active_code());
}

static void test_oil_pressure_ok_below_rpm_threshold(void)
{
    CanMetrics m        = fresh_metrics();
    m.engine_rpm        = 2000.0f;
    m.oil_pressure_volt = 1.5f;

    AlertManager am;
    am.update(m);
    mock_advance_millis(1000);
    update_confirmed(am, m);

    TEST_ASSERT_FALSE(am.has_active_alert());
}

static void test_oil_pressure_uses_high_threshold_above_rpm_limit(void)
{
    // Выше 3000 об/мин минимум уже 2.9 В — те же 2.0 В теперь авария
    CanMetrics m        = fresh_metrics();
    m.engine_rpm        = 4000.0f;
    m.oil_pressure_volt = 2.0f;

    AlertManager am;
    am.update(m);
    mock_advance_millis(1000);
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E08", am.active_code());
}

static void test_oil_pressure_ok_above_rpm_limit(void)
{
    CanMetrics m        = fresh_metrics();
    m.engine_rpm        = 4000.0f;
    m.oil_pressure_volt = 3.0f;

    AlertManager am;
    am.update(m);
    mock_advance_millis(1000);
    update_confirmed(am, m);

    TEST_ASSERT_FALSE(am.has_active_alert());
}

static void test_oil_pressure_check_skipped_when_engine_stopped(void)
{
    // Двигатель заглушен: давления нет и быть не должно
    CanMetrics m        = fresh_metrics();
    m.engine_rpm        = 0.0f;
    m.oil_pressure_volt = 0.1f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_FALSE(am.has_active_alert());
}

// ── E09: дельта температур масла и антифриза ─────────────────────────────────

static void test_oil_coolant_delta_triggers_e09(void)
{
    CanMetrics m     = fresh_metrics();
    m.engine_oil     = 95.0f;
    m.engine_coolant = 78.0f; // дельта 17 при пороге 14

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E09", am.active_code());
}

static void test_negative_delta_does_not_trigger(void)
{
    // Масло холоднее антифриза — это норма на прогреве
    CanMetrics m     = fresh_metrics();
    m.engine_oil     = 60.0f;
    m.engine_coolant = 90.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_FALSE(am.has_active_alert());
}

static void test_last_triggered_check_wins(void)
{
    // Сработали и E01, и E09 — активным остается последний по порядку проверок,
    // но в журнал попадают оба
    CanMetrics m     = fresh_metrics();
    m.engine_oil     = 99.0f;
    m.engine_coolant = 80.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E09", am.active_code());
    TEST_ASSERT_EQUAL_UINT8(2, am.log_count());
}

// ── Режимы повтора ───────────────────────────────────────────────────────────

static void test_retrigger_is_debounced(void)
{
    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;

    AlertManager am;
    update_confirmed(am, m);
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    // Внутри окна антидребезга повторов нет
    mock_advance_millis(ALERT_RETRIGGER_MS_DEF - 1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    // Ровно на границе окно уже закрыто
    mock_advance_millis(1);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(2, buzzer_alert_count);
}

static void test_once_mode_triggers_only_once(void)
{
    AlertManager am;
    // enabled = false переводит проверку в режим «один раз, пока код в журнале»
    TEST_ASSERT_TRUE(am.checks_from_json(E01_ONCE_JSON));

    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;

    update_confirmed(am, m);
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    mock_advance_millis(ALERT_RETRIGGER_MS_DEF * 10);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);
}

static void test_once_mode_alerts_again_after_clear_log(void)
{
    // Однократность держится на записи в журнале, а не на флаге сессии:
    // стерли код из памяти — при сохранившейся неисправности алерт повторяется
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json(E01_ONCE_JSON));

    update_confirmed(am, fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    TEST_ASSERT_TRUE(am.clear_log());

    // Условие не снималось, отсчет подтверждения давно закончился
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(2, buzzer_alert_count);
    TEST_ASSERT_EQUAL_UINT8(1, am.log_count());
    TEST_ASSERT_EQUAL_STRING("E01", am.active_code());
}

static void test_once_mode_stays_silent_while_code_in_log(void)
{
    // Перезагрузка МК больше не «прощает» код: он загружается из /alerts.json,
    // значит однократная проверка молчит, пока журнал не очистили
    mock_fs_files[CHECKS_CONFIG_FILE] = E01_ONCE_JSON;
    mock_fs_files[ALERTS_LOG_FILE] =
        "[{\"code\":\"E01\",\"description\":\"Масло\",\"count\":1}]";

    AlertManager am;
    am.init();

    update_confirmed(am, fresh_metrics_with_oil_high());

    TEST_ASSERT_EQUAL_UINT32(0, buzzer_alert_count);
    TEST_ASSERT_FALSE(am.has_active_alert());
}

static void test_clear_log_resets_retrigger_debounce(void)
{
    // В режиме повтора очистка журнала тоже обнуляет антидребезг —
    // ждать конца 15-секундного окна после очистки не нужно
    AlertManager am;
    update_confirmed(am, fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(1, buzzer_alert_count);

    TEST_ASSERT_TRUE(am.clear_log());

    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(2, buzzer_alert_count);
}

static void test_active_alert_expires(void)
{
    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;

    AlertManager am;
    update_confirmed(am, m);
    TEST_ASSERT_TRUE(am.has_active_alert());

    mock_advance_millis(ALERT_DISPLAY_MS - 1);
    TEST_ASSERT_TRUE(am.has_active_alert());

    mock_advance_millis(1);
    TEST_ASSERT_FALSE(am.has_active_alert());
}

static void test_active_display_name_matches_definition(void)
{
    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;

    AlertManager am;
    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("ENGINE OIL\nTemperature\nHIGH", am.active_display_name());
    TEST_ASSERT_EQUAL_STRING(AlertManager::CHECK_DEFS[0].description, am.active_description());
}

// ── Журнал ───────────────────────────────────────────────────────────────────

static void test_log_deduplicates_by_code(void)
{
    AlertManager am;
    update_confirmed(am, fresh_metrics_with_oil_high());

    mock_advance_millis(ALERT_RETRIGGER_MS_DEF);
    am.update(fresh_metrics_with_oil_high());

    TEST_ASSERT_EQUAL_UINT8(1, am.log_count());

    // Счетчик срабатываний растет внутри той же записи
    String json = am.log_to_json();
    TEST_ASSERT_TRUE(json.find("\"count\":2") != std::string::npos);
    TEST_ASSERT_TRUE(json.find("\"code\":\"E01\"") != std::string::npos);
}

static void test_log_records_distinct_codes(void)
{
    CanMetrics m      = fresh_metrics();
    m.engine_oil      = 99.0f;
    m.battery_voltage = 11.0f;

    AlertManager am;
    update_confirmed(am, m);
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(m);

    TEST_ASSERT_EQUAL_UINT8(2, am.log_count());
}

static void test_log_is_persisted(void)
{
    AlertManager am;
    update_confirmed(am, fresh_metrics_with_oil_high());

    TEST_ASSERT_TRUE(mock_fs_files.count(ALERTS_LOG_FILE) != 0);
    TEST_ASSERT_TRUE(mock_fs_files[ALERTS_LOG_FILE].find("E01") != std::string::npos);
    // Временный файл атомарной записи не остается на флеше
    TEST_ASSERT_EQUAL_UINT32(0, mock_fs_files.count(std::string(ALERTS_LOG_FILE) + ".tmp"));
}

static void test_clear_log_empties_log_and_file(void)
{
    AlertManager am;
    update_confirmed(am, fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT8(1, am.log_count());

    TEST_ASSERT_TRUE(am.clear_log());

    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
    TEST_ASSERT_EQUAL_STRING("", am.active_code());
    TEST_ASSERT_EQUAL_UINT32(0, mock_fs_files.count(ALERTS_LOG_FILE));
    TEST_ASSERT_EQUAL_STRING("[]", am.log_to_json().c_str());
}

// ── Конфиг проверок ──────────────────────────────────────────────────────────

static void test_checks_to_json_exposes_defaults(void)
{
    AlertManager am;

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, am.checks_to_json()));

    TEST_ASSERT_EQUAL_FLOAT(98.0f, doc["E01"]["param1"].as<float>());
    TEST_ASSERT_TRUE(doc["E01"]["enabled"].as<bool>());
    TEST_ASSERT_EQUAL_FLOAT(3000.0f, doc["E08"]["param1"].as<float>());
    TEST_ASSERT_EQUAL_FLOAT(1.4f, doc["E08"]["param2"].as<float>());
    TEST_ASSERT_EQUAL_FLOAT(2.9f, doc["E08"]["param3"].as<float>());
}

static void test_checks_from_json_changes_threshold(void)
{
    AlertManager am;
    TEST_ASSERT_TRUE(am.checks_from_json(
        "{\"E01\":{\"enabled\":true,\"param1\":80.0,\"param2\":0.0,\"param3\":0.0}}"));

    CanMetrics m = fresh_metrics();
    m.engine_oil = 85.0f; // выше нового порога, ниже заводского

    update_confirmed(am, m);

    TEST_ASSERT_EQUAL_STRING("E01", am.active_code());
}

static void test_checks_from_json_rejects_invalid(void)
{
    AlertManager am;
    TEST_ASSERT_FALSE(am.checks_from_json("{ это не json"));
}

static void test_checks_from_json_is_persisted(void)
{
    AlertManager am;
    am.checks_from_json(
        "{\"E01\":{\"enabled\":true,\"param1\":80.0,\"param2\":0.0,\"param3\":0.0}}");

    TEST_ASSERT_TRUE(mock_fs_files.count(CHECKS_CONFIG_FILE) != 0);
    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("80") != std::string::npos);
}

// ── Инициализация и миграция файлов ──────────────────────────────────────────

static void test_init_creates_checks_file_when_missing(void)
{
    AlertManager am;
    TEST_ASSERT_TRUE(am.init());

    TEST_ASSERT_TRUE(mock_fs_files.count(CHECKS_CONFIG_FILE) != 0);
    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("E09") != std::string::npos);
}

static void test_init_backfills_missing_checks(void)
{
    // Файл от старой прошивки: в нем есть только E01, остальных проверок нет
    mock_fs_files[CHECKS_CONFIG_FILE] =
        "{\"E01\":{\"enabled\":true,\"param1\":42.0,\"param2\":0.0,\"param3\":0.0}}";

    AlertManager am;
    am.init();

    // Недостающие проверки дописаны заводскими значениями
    TEST_ASSERT_TRUE(mock_fs_files[CHECKS_CONFIG_FILE].find("E09") != std::string::npos);

    // При этом настройка пользователя из файла не потеряна
    CanMetrics m = fresh_metrics();
    m.engine_oil = 43.0f;
    update_confirmed(am, m);
    TEST_ASSERT_EQUAL_STRING("E01", am.active_code());
}

static void test_init_loads_existing_log(void)
{
    mock_fs_files[ALERTS_LOG_FILE] =
        "[{\"code\":\"E05\",\"description\":\"Обороты\",\"count\":7}]";

    AlertManager am;
    am.init();

    TEST_ASSERT_EQUAL_UINT8(1, am.log_count());
    TEST_ASSERT_TRUE(am.log_to_json().find("\"count\":7") != std::string::npos);
}

static void test_init_survives_corrupted_log(void)
{
    mock_fs_files[ALERTS_LOG_FILE] = "{ обрезанный ф";

    AlertManager am;
    am.init();

    TEST_ASSERT_EQUAL_UINT8(0, am.log_count());
    // Битый файл удаляется, чтобы не мешать следующим запускам
    TEST_ASSERT_EQUAL_UINT32(0, mock_fs_files.count(ALERTS_LOG_FILE));
}

static void test_ble_events_include_raise_repeat_and_clear(void)
{
    AlertManager am;
    am.update(fresh_metrics_with_oil_high());
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(fresh_metrics_with_oil_high());

    AlertTransition event = {};
    TEST_ASSERT_EQUAL_UINT32(1, am.event_next_index());
    TEST_ASSERT_TRUE(am.event_at(0, event));
    TEST_ASSERT_TRUE(event.raised);
    TEST_ASSERT_EQUAL_UINT8(ALERT_ENGINE_OIL_TEMP_HIGH, event.code);
    TEST_ASSERT_EQUAL_UINT8(METRIC_ENGINE_OIL_TEMP, event.metric_id);
    TEST_ASSERT_EQUAL_INT16(990, event.value);

    mock_advance_millis(ALERT_RETRIGGER_MS_DEF);
    am.update(fresh_metrics_with_oil_high());
    TEST_ASSERT_EQUAL_UINT32(2, am.event_next_index());
    TEST_ASSERT_TRUE(am.event_at(1, event));
    TEST_ASSERT_TRUE(event.raised);

    am.update(fresh_metrics());
    TEST_ASSERT_EQUAL_UINT32(3, am.event_next_index());
    TEST_ASSERT_TRUE(am.event_at(2, event));
    TEST_ASSERT_FALSE(event.raised);
}

// ── Устаревшие данные ────────────────────────────────────────────────────────

static void test_stale_metrics_do_not_trigger(void)
{
    CanMetrics m = fresh_metrics();
    m.engine_oil = 99.0f;

    mock_advance_millis(3600000); // час без единого кадра

    AlertManager am;
    am.update(m, 1000);
    mock_advance_millis(ALERT_CONFIRM_MS_DEF);
    am.update(m, 1000);

    TEST_ASSERT_FALSE(am.has_active_alert());
    TEST_ASSERT_EQUAL_UINT32(0, am.event_next_index());
}

int main(int, char **)
{
    UNITY_BEGIN();

    RUN_TEST(test_normal_metrics_do_not_trigger);
    RUN_TEST(test_zero_timestamp_skips_check);

    RUN_TEST(test_alert_needs_full_confirm_window);
    RUN_TEST(test_brief_spike_does_not_trigger);
    RUN_TEST(test_confirm_window_restarts_after_recovery);
    RUN_TEST(test_missing_data_restarts_confirm_window);

    RUN_TEST(test_timing_defaults);
    RUN_TEST(test_custom_confirm_delays_alert);
    RUN_TEST(test_zero_confirm_triggers_immediately);
    RUN_TEST(test_custom_retrigger_interval);
    RUN_TEST(test_timing_values_are_clamped);
    RUN_TEST(test_timing_ignores_garbage);
    RUN_TEST(test_timing_is_persisted);
    RUN_TEST(test_init_loads_timing_from_file);
    RUN_TEST(test_init_backfills_missing_timing);

    RUN_TEST(test_engine_oil_high_triggers_e01);
    RUN_TEST(test_threshold_is_strict);
    RUN_TEST(test_engine_coolant_high_triggers_e02);
    RUN_TEST(test_radiator_high_triggers_e03);
    RUN_TEST(test_cvt_high_triggers_e04);
    RUN_TEST(test_rpm_overspeed_triggers_e05);
    RUN_TEST(test_battery_low_triggers_e06);
    RUN_TEST(test_battery_high_triggers_e07);
    RUN_TEST(test_battery_check_waits_for_one_second_above_500_rpm);

    RUN_TEST(test_oil_pressure_shutdown_and_restart);
    RUN_TEST(test_oil_pressure_stale_rpm_resets_wait);
    RUN_TEST(test_oil_pressure_low_below_rpm_threshold);
    RUN_TEST(test_oil_pressure_ok_below_rpm_threshold);
    RUN_TEST(test_oil_pressure_uses_high_threshold_above_rpm_limit);
    RUN_TEST(test_oil_pressure_ok_above_rpm_limit);
    RUN_TEST(test_oil_pressure_check_skipped_when_engine_stopped);

    RUN_TEST(test_oil_coolant_delta_triggers_e09);
    RUN_TEST(test_negative_delta_does_not_trigger);
    RUN_TEST(test_last_triggered_check_wins);

    RUN_TEST(test_retrigger_is_debounced);
    RUN_TEST(test_once_mode_triggers_only_once);
    RUN_TEST(test_once_mode_alerts_again_after_clear_log);
    RUN_TEST(test_once_mode_stays_silent_while_code_in_log);
    RUN_TEST(test_clear_log_resets_retrigger_debounce);
    RUN_TEST(test_active_alert_expires);
    RUN_TEST(test_active_display_name_matches_definition);

    RUN_TEST(test_log_deduplicates_by_code);
    RUN_TEST(test_log_records_distinct_codes);
    RUN_TEST(test_log_is_persisted);
    RUN_TEST(test_clear_log_empties_log_and_file);

    RUN_TEST(test_checks_to_json_exposes_defaults);
    RUN_TEST(test_checks_from_json_changes_threshold);
    RUN_TEST(test_checks_from_json_rejects_invalid);
    RUN_TEST(test_checks_from_json_is_persisted);

    RUN_TEST(test_init_creates_checks_file_when_missing);
    RUN_TEST(test_init_backfills_missing_checks);
    RUN_TEST(test_init_loads_existing_log);
    RUN_TEST(test_init_survives_corrupted_log);
    RUN_TEST(test_ble_events_include_raise_repeat_and_clear);

    RUN_TEST(test_stale_metrics_do_not_trigger);

    return UNITY_END();
}
