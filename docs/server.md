# Running a server

A server keeps one world going with nobody at its keyboard, for up to eight people who join it from
the ordinary game by typing its address. It is one program and one folder of its own, needs no
graphics, and runs as an ordinary user. **Ubuntu 22.04 or later is what is supported**; the same
program builds and runs on Windows, which is handy for trying it at home.

Everybody who joins needs the same version of the game as the server: make both from one commit
(step 6). One that differs is refused, and told how.

What it needs: see "How big a machine" at the end.

## The short way

One script does steps 1 and 2, and step 6 when it is run again. As the user you log in with (not
root):

```bash
sudo apt update && sudo apt install -y git
git clone https://github.com/bobmitch/biomes2.git
bash biomes2/tools/package/install_server.sh
```

On a machine with under 2 GB of memory put a `1` after it, and see step 1 about swap. It backs the
worlds up in your own folder before it replaces a server that is there. Then go on from step 3. To
update, run its last line again. The steps by hand:

## 1. Build it, on the server itself

As the user you log in with (not root):

```bash
sudo apt update
sudo apt install -y git cmake g++ make python3 libssl-dev
git clone https://github.com/bobmitch/biomes2.git
cd biomes2
git submodule update --init --depth 1 third_party/JoltPhysics third_party/lua third_party/recastnavigation third_party/GameNetworkingSockets third_party/protobuf
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --target server -j 2
./build/server --self-test same
```

The last line checks that the ground on this machine is the ground on Windows: every line should
begin `ok`. The compiler wants up to about 1 GB for each `-j`. On a machine of 1 GB use `-j 1`, and
give it some swap first:

```bash
sudo fallocate -l 2G /swapfile && sudo chmod 600 /swapfile && sudo mkswap /swapfile && sudo swapon /swapfile
```

## 2. Install it

```bash
python3 -I tools/package/package.py server
sudo useradd --system --home-dir /var/lib/biomes2 --shell /usr/sbin/nologin biomes
sudo mkdir -p /opt/biomes2
sudo tar -xzf build/package/biomes2-*-server.tar.gz -C /opt/biomes2 --strip-components=1
sudo cp /opt/biomes2/tools/package/biomes2.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now biomes2
```

The program is in `/opt/biomes2`, which it cannot write to. Everything it writes is in its **home**,
`/var/lib/biomes2`.

## 3. The password, and the other settings

The first start makes a world, and a `server.cfg` with a password nobody else has:

```bash
sudo cat /var/lib/biomes2/server.cfg
```

```
name = A server          what those who join are told it is called
world = world            the folder of the world in worlds/
seed = 364896106         which world a new one is; one that is there already keeps its own
password = w9c9-xc6c-s5k4
port = 7636              UDP
players = 8              at most 8
autosave = 5             minutes, while somebody is in
```

Change what you like with `sudo nano /var/lib/biomes2/server.cfg` and restart it (step 5). Another
`address =` line makes it listen at that address alone. With an empty password anybody who finds
the address can come in, and could wreck the world: keep one, and give it only to your testers.

## 4. Open the port

The game uses **UDP 7636**, and nothing else.

```bash
sudo ufw allow 7636/udp
```

Many hosts have a firewall of their own as well, in their control panel ("Firewall", "Security
group", "Networking"): add a rule there that lets UDP 7636 in from anywhere. The address to give
your testers is the machine's public IPv4 address, which the control panel shows (the numbers: the
game does not look up names). If the port is
not 7636, they type it too: `203.0.113.7:7700`.

## 5. Day to day

```bash
sudo systemctl status biomes2            # is it running
journalctl -u biomes2 -f                 # its log, as it goes (Ctrl-C to stop reading)
sudo systemctl restart biomes2           # after a change to server.cfg
sudo systemctl stop biomes2
```

It saves every few minutes while somebody is in, whenever somebody leaves, and as it stops; and
everybody's character is saved at the same moments, on their own machines. With nobody in it the
world stands still.

Orders to the one that is running are given by its own user:

```bash
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 who
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 "say restarting in five minutes"
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 "kick Theseus"
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 "ban Theseus"
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 bans
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 "unban 203.0.113.9"
sudo -u biomes /opt/biomes2/server --tell /var/lib/biomes2 save
```

`who` lists the people, their addresses and pings, and what the server is costing the machine. A ban
is of an address, which somebody can change: the sure way to be rid of a person is to change the
password and tell the others.

## 6. A new version

The server and your testers have to change together. On the server:

```bash
cd ~/biomes2
git pull
git submodule update --init --depth 1 third_party/JoltPhysics third_party/lua third_party/recastnavigation third_party/GameNetworkingSockets third_party/protobuf
cmake --build build/cmake --target server -j 2
rm -rf build/package
python3 -I tools/package/package.py server
sudo systemctl stop biomes2
sudo tar -czf ~/biomes2-before.tar.gz -C /var/lib/biomes2 .
sudo rm -rf /opt/biomes2 && sudo mkdir /opt/biomes2
sudo tar -xzf build/package/biomes2-*-server.tar.gz -C /opt/biomes2 --strip-components=1
sudo systemctl start biomes2
journalctl -u biomes2 -n 5
```

And on the Windows PC where the game is built, from the same commit (`git log -1` on both says
which):

```powershell
tools\validate\build.bat
```

```powershell
python -I tools/package/package.py game
```

It leaves `build\package\biomes2-<commit>-windows.zip`, about 450 MB, to be sent however you like. It takes some
minutes: the packed game is run once, to see that it lacks nothing.
A tester unpacks it, runs `engine.exe`, and chooses Join a friend. The textures and models must have
been fetched on that PC, as for building the game.

A world made by another version of the *world generator* cannot be opened: the server says so and
stops, and the world is left as it was. Its number is in `version.txt`.

## 7. Backing up, and moving a world

A world is the folder `/var/lib/biomes2/worlds/<name>`. A save is written beside the last and put in
its place when it is whole, so a copy is good at any time; the save before is `<name>.old`.

```bash
sudo tar -czf ~/biomes2-$(date +%F).tar.gz -C /var/lib/biomes2 worlds server.cfg bans.txt 2>/dev/null
```

Put `sudo crontab -e` to work with a line like this for one every night, kept a week (the folder
`/var/backups` is there already):

```
0 5 * * * tar -czf /var/backups/biomes2-$(date +\%u).tar.gz -C /var/lib/biomes2 worlds server.cfg
```

**From a game to the server.** The world is `build\saves\worlds\<name>` in the game's folder. Copy it
up (from the PC), then put it in place with the server stopped:

```powershell
scp -r build\saves\worlds\crete you@203.0.113.7:crete
```

```bash
sudo systemctl stop biomes2
sudo mv ~/crete /var/lib/biomes2/worlds/crete
sudo chown -R biomes:biomes /var/lib/biomes2/worlds
sudo sed -i 's/^world = .*/world = crete/' /var/lib/biomes2/server.cfg
sudo systemctl start biomes2
```

**From the server to a game**: the same folder, the other way, into `build\saves\worlds`. Characters
do not move with it: they are on each player's own machine, in `build\saves\characters`.

## 8. When something is wrong

| What is seen | What it is |
| --- | --- |
| "nobody answered" when joining | The address, or the port is not open: both firewalls (step 4), and UDP, not TCP |
| "that is not the password" | Five wrong ones from an address and it is not listened to for ten minutes |
| "... differs", "another version" | The two are not of one commit (step 6) |
| the service stops at once | `journalctl -u biomes2 -n 20` says why: a line of `server.cfg`, a port in use, a world it cannot open |
| "NOT SAVED" in the log | The disk is full, or the home is not the service's own: `df -h`, `sudo chown -R biomes:biomes /var/lib/biomes2` |

A save that cannot be read whole is never opened, and never written over: put `<name>.old` or a
backup in its place.

## 9. On Windows, to try it

From the game's folder:

```powershell
build\server.exe --home build\my-server
```

It stops on Ctrl-C. Join it from the game at `127.0.0.1`, with the password in
`build\my-server\server.cfg`.

## How big a machine

**Two processors ("vCPU") and 2 GB of memory, with any disk of 10 GB or more**, is a comfortable
choice for eight, and mostly for the sake of building it there: the server itself takes under 100 MB.
One processor and 1 GB runs it too, if most people keep together.

Measured on Windows with a desktop processor (Ryzen 7 5800X3D), by players who are not there
(`server --crowd`); a step has 16.7 ms. **A processor of a cheap VPS may be two or three times
slower, and none has been tried yet.**

| | A step, mean / worst | Processors used | Memory | Sent out, all together |
| --- | --- | --- | --- | --- |
| 1 player | 0.18 / 0.8 ms | 0.06 | 39 MB | 0.2 KB/s |
| 4 together | 0.24 / 1.2 ms | 0.22 | 39 MB | 9 KB/s |
| 8 together | 0.23 / 1.3 ms | 0.24 | 39 MB | 28 KB/s |
| 8 together in a played world, 28 creatures | 0.9 / 27 ms | 0.53 | 38 MB | 49 KB/s |
| 4 apart, each running their own way | 0.31 / 3.2 ms | 1.3 | 63 MB | 2 KB/s |
| 8 apart, the same | 0.46 / 2.6 ms | 2.2 | 73 MB | 4 to 10 KB/s |
| 8 apart, held to two processors | 1.2 / 78 ms | 2.0 | 63 MB | the same |
| 8 apart, held to one | 4.2 / 140 ms | 1.0 | 60 MB | the same |

What costs is country nobody has been in, made ready as people run through it. Short of processors
the world goes on, and creatures come to life there later. Each person is sent a few KB a second and
sends about 1.5: eight of them for a whole evening come to about 1 GB.
