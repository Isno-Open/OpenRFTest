/* Le pilote en vrai, face a deux CC1101 simules au niveau des ordres SPI : ordres perdus, puce absente, bus en panne. */
#include <stdio.h>
#include <string.h>
#include "../main/cc1101.c"

int lock_depth, log_lines;
static uint8_t marc[BOARD_RADIO_COUNT];
static int deaf_idle[BOARD_RADIO_COUNT];   /* nombre de SIDLE ignores ; -1 : sourde aussi a SRES */
static bool absent[BOARD_RADIO_COUNT], dead_bus;
static int transfers, devices;
static double us;
static int fails;
#define OK(c, m) do { if (!(c)) { printf("ECHEC %s (ligne %d)\n", m, __LINE__); fails++; } } while (0)

void vTaskDelay(int ms) { us += ms * 1000.0; }
void esp_rom_delay_us(unsigned d) { us += d; }
int spi_bus_add_device(int h, const spi_device_interface_config_t *d, spi_device_handle_t *out) { (void)h; (void)d; *out = devices++; return ESP_OK; }
int spi_device_polling_transmit(spi_device_handle_t r, spi_transaction_t *t)
{
    transfers++; us += t->length;
    if (dead_bus) return ESP_FAIL;
    const uint8_t *tx = t->tx_buffer; uint8_t *rx = t->rx_buffer;
    memset(rx, 0, t->length / 8);
    if (absent[r]) { memset(rx, 0xFF, t->length / 8); return ESP_OK; }
    if (t->length == 8) {
        if (tx[0] == SIDLE) { if (deaf_idle[r] == 0) marc[r] = 1; else if (deaf_idle[r] > 0) deaf_idle[r]--; }
        else if (tx[0] == SRES) { if (deaf_idle[r] >= 0) marc[r] = 1; }
        else if (tx[0] == STX) marc[r] = 0x13;
        else if (tx[0] == SRX) marc[r] = 0x0D;
    } else if (tx[0] == (MARCSTATE | 0xC0)) rx[1] = marc[r];
    return ESP_OK;
}

int main(void)
{
    const cc1101_state_t tx = { .freq_hz = 868350000, .baud = 1200, .pa = 0x60, .tx = true };
    cc1101_setup();
    marc[0] = 0x13; OK(cc1101_idle(0) && marc[0] == 1, "arret simple");
    marc[0] = 0x13; deaf_idle[0] = 2; OK(cc1101_idle(0) && marc[0] == 1, "deux ordres perdus : reprise");
    marc[0] = 0x13; deaf_idle[0] = 100; OK(cc1101_idle(0) && marc[0] == 1, "sourde a SIDLE : remise a zero"); deaf_idle[0] = 0;
    marc[0] = 0x13; deaf_idle[0] = -1; OK(!cc1101_idle(0), "arret impossible : dit, pas cache");
    OK(!cc1101_apply(1, &tx) && marc[1] != 0x13, "jamais deux emetteurs");
    deaf_idle[0] = 0; OK(cc1101_apply(1, &tx) && marc[1] == 0x13 && marc[0] == 1, "la seconde part quand la premiere s'est tue");
    marc[1] = 1; absent[1] = true; us = 0; OK(!cc1101_idle(1) && us < 20000, "puce absente : dit, en moins de 20 ms");
    OK(cc1101_apply(0, &tx) && marc[0] == 0x13, "une puce absente n'empeche pas l'autre"); absent[1] = false;
    dead_bus = true; log_lines = 0; OK(!cc1101_idle(0) && log_lines <= 1, "bus en panne : ni redemarrage, ni flot de journal");
    dead_bus = false; OK(cc1101_idle(0) && marc[0] == 1, "bus revenu : arret");
    printf(fails ? "%d echec(s)\n" : "pilote : tout est bon\n", fails);
    return fails != 0;
}
