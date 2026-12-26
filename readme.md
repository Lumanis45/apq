# APQ - AUR package query

It's a small aur helper for arch linux.
Writen in C. 

### Build and install
```bash
sudo pacman -S --needed base-devel git curl jansson sudo;
make;
make test;
# default install prefix /usr/local/bin/apq
sudo make install;
```
### Uninstall
```bash
sudo make uninstall
```

### Base usage
Install packages: `apq -S package`  
Update packages: `apq OR apq -Syu`  
List installed aur packages: `apq -Q`  
Remove aur packages: `apq -R package`  
