import {closeSync, existsSync, fsyncSync, ftruncateSync, openSync, readFileSync, statSync, writeSync} from 'node:fs';

const logLimit = 32 * 1024 * 1024;
const idPattern = /^[0-9a-f]{32}$/;
const validName = value => typeof value === 'string' && /^[A-Za-z0-9 _-]{1,16}$/.test(value);
const integer = (value, low, high) => Number.isSafeInteger(value) && value >= low && value <= high;

export function validResult(result) {
    return result && Object.keys(result).length === 3 &&
        integer(result.track, 0, 12) && integer(result.place, 1, 10) &&
        (result.time === 0 || integer(result.time, 1000, 90000));
}

export function openLeaderboard(path) {
    const played = new Set();
    const standings = new Map();
    const recent = [];
    let length = 0;

    function validate(race) {
        if (!idPattern.test(race.id) || !Array.isArray(race.results) ||
            race.results.length < 2 || race.results.length > 4) throw new Error('Invalid race record');
        const tracks = new Set(), places = new Set(), drivers = new Set();
        let finished = 0;
        for (const {driver, name, result} of race.results) {
            if (!idPattern.test(driver) || !validName(name) || !validResult(result)) throw new Error('Invalid driver result');
            tracks.add(result.track);
            if(result.time){places.add(result.place);++finished;}
            drivers.add(driver);
        }
        if (tracks.size !== 1 || !finished || places.size !== finished || drivers.size !== race.results.length) {
            throw new Error('Cabinets reported inconsistent race results');
        }
        return [...race.results].sort((a, b) => Number(b.result.time > 0) - Number(a.result.time > 0) || a.result.place - b.result.place || a.driver.localeCompare(b.driver));
    }

    function add(id, results) {
        played.add(id);
        recent.unshift({track: results[0].result.track, drivers: results.map(({name,result}) => ({name,...result}))});
        if(recent.length>5)recent.pop();
        for (const [rank, entry] of results.entries()) {
            const driver = standings.get(entry.driver) ?? {points: 0, wins: 0, races: 0};
            driver.name = entry.name;
            driver.wins += Number(rank === 0);
            if(entry.result.time)driver.points += results.length - rank;
            driver.races += 1;
            standings.set(entry.driver, driver);
        }
    }

    if (path && existsSync(path)) {
        if (statSync(path).size > logLimit) throw new Error('Leaderboard storage limit exceeded');
        const contents = readFileSync(path);
        const goodLength = contents.lastIndexOf(10) + 1;
        for (const line of contents.subarray(0, goodLength).toString('utf8').split('\n')) {
            if (!line) continue;
            const race = JSON.parse(line);
            const results = validate(race);
            if (!played.has(race.id)) add(race.id, results);
        }
        // A process interruption can leave a partial final record.
        if (goodLength !== contents.length) {
            const file = openSync(path, 'r+');
            try { ftruncateSync(file, goodLength); fsyncSync(file); } finally { closeSync(file); }
        }
        length = goodLength;
    }

    return {
        enabled: Boolean(path),
        write(race) {
            if (!path) throw new Error('Leaderboard storage is unavailable');
            if (played.has(race.id)) return;
            const results = validate(race);
            const data = Buffer.from(JSON.stringify(race) + '\n');
            if (length + data.length > logLimit) throw new Error('Leaderboard storage limit exceeded');
            const file = openSync(path, 'a', 0o600);
            try {
                if (writeSync(file, data) !== data.length) throw new Error('Incomplete race record');
                fsyncSync(file);
            } catch (error) {
                ftruncateSync(file, length);
                fsyncSync(file);
                throw error;
            } finally {
                closeSync(file);
            }
            length += data.length;
            add(race.id, results);
        },
        recent() { return [...recent]; },
        top() {
            return Array.from(standings, ([id, player]) => ({id, ...player}))
                .sort((a, b) => b.points - a.points || b.wins - a.wins || b.races - a.races || a.id.localeCompare(b.id))
                .slice(0, 20).map(({id, ...player}) => player);
        }
    };
}
