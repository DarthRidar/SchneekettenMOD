// Schneeketten MOD - Eintrag fuer den Homebrew Launcher (ps5-payload-dev/websrv)
// Startet den Dienst (falls er noch nicht laeuft) und oeffnet danach die Oberflaeche.
async function main() {
    const PAYLOAD = window.workingDir + '/eboot.elf';
    const UI = 'http://127.0.0.1:9478/';
    return {
        mainText: "Schneeketten MOD",
        secondaryText: 'Mod-Garage fuer SnowRunner',
        onclick: async () => {
            setTimeout(() => { window.location.href = UI; }, 2500);
            return { path: PAYLOAD, args: '' };
        }
    };
}
